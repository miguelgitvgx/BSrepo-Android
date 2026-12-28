// ─────────────────────────────────────────────────────────────────────────────
//  Panel flotante BSDodge para Android, 100% por JNI (sin Java en el proyecto):
//   · hilo propio con Looper: crea LinearLayout + CheckBox/SeekBar y lo
//     agrega con WindowManager.addView (tipo TYPE_APPLICATION + token de la
//     Activity → no hace falta permiso "dibujar sobre otras apps").
//   · el loop de 30 Hz lee los widgets por polling (isChecked/getProgress)
//     y actualiza cfg(); "Ocultar panel" redimensiona con updateViewLayout.
//   · todos los objetos JNI viven en global refs; cada función usa
//     PushLocalFrame/PopLocalFrame para no desbordar la tabla de refs locales.
// ─────────────────────────────────────────────────────────────────────────────
#include <jni.h>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "Log.hpp"
#include "Config.hpp"
#include "Offsets.hpp"
#include "JniMenu.hpp"

namespace {

JavaVM* gVm = nullptr;
std::atomic<bool> gBuilt{false};

jobject gAct = nullptr, gWm = nullptr, gRoot = nullptr, gLp = nullptr;
jobject gCbDodge = nullptr, gCbAim = nullptr, gCbXray = nullptr, gCbKill = nullptr, gCbHide = nullptr;
jobject gSbSmooth = nullptr, gSbLook = nullptr, gSbRange = nullptr, gSbPing = nullptr;

// ids cacheados (se llenan en buildMenu)
jmethodID gMidIsChecked = nullptr, gMidGetProgress = nullptr, gMidUpdateLayout = nullptr;

char  gCfgPath[512] = {0};
float gDensity = 3.f;
int   gWidthPx = 0, gPanelPx = 0, gMarginPx = 0, gTopPx = 0, gSmallW = 0, gSmallH = 0;
bool  gCollapsed = false;
int   gLastSmooth = -1, gLastLook = -1, gLastRange = -1, gLastPing = -1;

int dp(float v) { return static_cast<int>(v * gDensity + 0.5f); }

bool ensureVm() {
  if (gVm) return true;
  void* h = dlopen("libart.so", RTLD_NOW);
  if (!h) return false;
  typedef jint (*GetVmsFn)(JavaVM**, jsize, jsize*);
  auto fn = reinterpret_cast<GetVmsFn>(dlsym(h, "JNI_GetCreatedJavaVMs"));
  if (!fn) return false;
  JavaVM* vm = nullptr;
  jsize n = 0;
  if (fn(&vm, 1, &n) != JNI_OK || !vm || n < 1) return false;
  gVm = vm;
  return true;
}

JNIEnv* attachEnv() {
  JNIEnv* env = nullptr;
  if (gVm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) return env;
  if (gVm->AttachCurrentThread(&env, nullptr) != JNI_OK) return nullptr;
  return env;
}

void jerr(JNIEnv* env, const char* where) {
  if (env->ExceptionCheck()) {
    LOGE("JNI exception en %s", where);
    env->ExceptionDescribe();
    env->ExceptionClear();
  }
}

jclass cls(JNIEnv* env, const char* name) {
  jclass c = env->FindClass(name);
  if (!c) jerr(env, name);
  return c;
}

// ── Activity actual (ActivityThread.mActivities; todo framework) ─────────────
// Devuelve un ref local promovido al frame del llamador.
jobject getWindowToken(JNIEnv* env, jobject act) {
  if (env->PushLocalFrame(16) < 0) return nullptr;
  jobject tok = nullptr;
  jclass actCls = env->GetObjectClass(act);
  jmethodID getWindow = actCls ? env->GetMethodID(actCls, "getWindow", "()Landroid/view/Window;") : nullptr;
  jobject win = getWindow ? env->CallObjectMethod(act, getWindow) : nullptr;
  jclass winCls = cls(env, "android/view/Window");
  jmethodID getDecor = winCls ? env->GetMethodID(winCls, "getDecorView", "()Landroid/view/View;") : nullptr;
  jobject decor = (win && getDecor) ? env->CallObjectMethod(win, getDecor) : nullptr;
  jclass viewCls = cls(env, "android/view/View");
  jmethodID getTok = viewCls ? env->GetMethodID(viewCls, "getWindowToken", "()Landroid/os/IBinder;") : nullptr;
  tok = (decor && getTok) ? env->CallObjectMethod(decor, getTok) : nullptr;
  jerr(env, "getWindowToken");
  return env->PopLocalFrame(tok);
}

jobject findActivity(JNIEnv* env) {
  if (env->PushLocalFrame(64) < 0) return nullptr;
  jobject result = nullptr;

  jclass atCls = cls(env, "android/app/ActivityThread");
  jmethodID cur = atCls ? env->GetStaticMethodID(atCls, "currentActivityThread", "()Landroid/app/ActivityThread;") : nullptr;
  jobject at = cur ? env->CallStaticObjectMethod(atCls, cur) : nullptr;
  jfieldID fMap = at ? env->GetFieldID(atCls, "mActivities", "Landroid/util/ArrayMap;") : nullptr;
  jobject map = fMap ? env->GetObjectField(at, fMap) : nullptr;
  jclass mapCls = map ? cls(env, "android/util/ArrayMap") : nullptr;
  jmethodID vals = mapCls ? env->GetMethodID(mapCls, "values", "()Ljava/util/Collection;") : nullptr;
  jobject coll = (map && vals) ? env->CallObjectMethod(map, vals) : nullptr;
  jclass collCls = coll ? cls(env, "java/util/Collection") : nullptr;
  jmethodID toArr = collCls ? env->GetMethodID(collCls, "toArray", "()[Ljava/lang/Object;") : nullptr;
  jobjectArray arr = (coll && toArr) ? static_cast<jobjectArray>(env->CallObjectMethod(coll, toArr)) : nullptr;

  if (arr) {
    const jsize n = env->GetArrayLength(arr);
    for (jsize i = 0; i < n && !result; ++i) {
      jobject rec = env->GetObjectArrayElement(arr, i);
      if (!rec) continue;
      jclass rc = env->GetObjectClass(rec);
      jfieldID fa = rc ? env->GetFieldID(rc, "activity", "Landroid/app/Activity;") : nullptr;
      jobject a = fa ? env->GetObjectField(rec, fa) : nullptr;
      if (a) {
        jobject tok = getWindowToken(env, a);
        if (tok) result = a;
      } else {
        jerr(env, "ActivityClientRecord.activity");
      }
    }
  }
  jerr(env, "findActivity");
  return env->PopLocalFrame(result);
}

// ── Constructores de widgets ────────────────────────────────────────────────
jobject makeText(JNIEnv* env, jobject act, const char* text, float size, jint color) {
  jclass c = cls(env, "android/widget/TextView");
  if (!c) return nullptr;
  jmethodID ctor = env->GetMethodID(c, "<init>", "(Landroid/content/Context;)V");
  jobject v = ctor ? env->NewObject(c, ctor, act) : nullptr;
  if (!v) { jerr(env, "TextView()"); return nullptr; }
  jstring js = env->NewStringUTF(text);
  env->CallVoidMethod(v, env->GetMethodID(c, "setText", "(Ljava/lang/CharSequence;)V"), js);
  env->CallVoidMethod(v, env->GetMethodID(c, "setTextSize", "(F)V"), size);
  env->CallVoidMethod(v, env->GetMethodID(c, "setTextColor", "(I)V"), color);
  return v;
}

jobject makeCheck(JNIEnv* env, jobject act, const char* text, bool on) {
  jclass c = cls(env, "android/widget/CheckBox");
  if (!c) return nullptr;
  jmethodID ctor = env->GetMethodID(c, "<init>", "(Landroid/content/Context;)V");
  jobject v = ctor ? env->NewObject(c, ctor, act) : nullptr;
  if (!v) { jerr(env, "CheckBox()"); return nullptr; }
  jstring js = env->NewStringUTF(text);
  env->CallVoidMethod(v, env->GetMethodID(c, "setText", "(Ljava/lang/CharSequence;)V"), js);
  env->CallVoidMethod(v, env->GetMethodID(c, "setTextColor", "(I)V"), static_cast<jint>(0xFFEAEAEA));
  jclass cb = cls(env, "android/widget/CompoundButton");
  jmethodID setC = cb ? env->GetMethodID(cb, "setChecked", "(Z)V") : nullptr;
  if (setC) env->CallVoidMethod(v, setC, static_cast<jboolean>(on));
  return v;
}

jobject makeSeek(JNIEnv* env, jobject act, int max, int prog) {
  jclass c = cls(env, "android/widget/SeekBar");
  if (!c) return nullptr;
  jmethodID ctor = env->GetMethodID(c, "<init>", "(Landroid/content/Context;)V");
  jobject v = ctor ? env->NewObject(c, ctor, act) : nullptr;
  if (!v) { jerr(env, "SeekBar()"); return nullptr; }
  if (max < 1) max = 1;
  if (prog < 0) prog = 0;
  if (prog > max) prog = max;
  env->CallVoidMethod(v, env->GetMethodID(c, "setMax", "(I)V"), max);
  env->CallVoidMethod(v, env->GetMethodID(c, "setProgress", "(I)V"), prog);
  return v;
}

void addChild(JNIEnv* env, jobject parent, jobject child, int w, int h) {
  if (!child) return;
  jclass linCls = cls(env, "android/widget/LinearLayout");
  jclass lpCls = cls(env, "android/widget/LinearLayout$LayoutParams");
  if (!linCls || !lpCls) return;
  jmethodID lpCtor = env->GetMethodID(lpCls, "<init>", "(II)V");
  jobject lp = lpCtor ? env->NewObject(lpCls, lpCtor, w, h) : nullptr;
  if (!lp) { jerr(env, "LinearLayout.LayoutParams"); return; }
  env->CallVoidMethod(parent, env->GetMethodID(linCls, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V"), child, lp);
  jerr(env, "addView");
}

void applyCollapse(JNIEnv* env, bool collapsed) {
  jclass lpCls = cls(env, "android/view/WindowManager$LayoutParams");
  if (!lpCls || !gLp || !gMidUpdateLayout) return;
  jfieldID fW = env->GetFieldID(lpCls, "width", "I");
  jfieldID fH = env->GetFieldID(lpCls, "height", "I");
  jfieldID fX = env->GetFieldID(lpCls, "x", "I");
  if (collapsed) {
    env->SetIntField(gLp, fW, gSmallW);
    env->SetIntField(gLp, fH, gSmallH);
    env->SetIntField(gLp, fX, gWidthPx - gSmallW - gMarginPx);
  } else {
    env->SetIntField(gLp, fW, gPanelPx);
    env->SetIntField(gLp, fH, -2 /*WRAP_CONTENT*/);
    env->SetIntField(gLp, fX, gWidthPx - gPanelPx - gMarginPx);
  }
  // OJO: desde este hilo (no-UI) updateViewLayout() dispararía
  // CalledFromWrongThreadException en view.setLayoutParams() → requestLayout().
  // Por eso llamamos directo a ViewRootImpl.setLayoutParams(lp,false), que sí es
  // thread-safe (sincroniza y postea la traversal al Choreographer del menú).
  bool done = false;
  jclass viewCls = cls(env, "android/view/View");
  jmethodID getVri = viewCls ? env->GetMethodID(viewCls, "getViewRootImpl", "()Landroid/view/ViewRootImpl;") : nullptr;
  jobject vri = getVri ? env->CallObjectMethod(gRoot, getVri) : nullptr;
  if (vri) {
    jclass vriCls = env->GetObjectClass(vri);
    jmethodID setLp = vriCls ? env->GetMethodID(vriCls, "setLayoutParams", "(Landroid/view/WindowManager$LayoutParams;Z)V") : nullptr;
    if (setLp) {
      env->CallVoidMethod(vri, setLp, gLp, JNI_FALSE);
      if (!env->ExceptionCheck()) done = true;
      else jerr(env, "ViewRootImpl.setLayoutParams");
    }
  }
  if (!done && gMidUpdateLayout) {   // fallback (puede fallar si lo llama el hilo del loop)
    env->CallVoidMethod(gWm, gMidUpdateLayout, gRoot, gLp);
    jerr(env, "updateViewLayout");
  }
}

bool buildMenu(JNIEnv* env, jobject act) {
  if (env->PushLocalFrame(160) < 0) return false;
  const Config& c0 = cfg();
  bool ok = false;
  jobject root = nullptr;
  jobject lp = nullptr;

  do {
    jclass ctxCls = cls(env, "android/content/Context");
    jclass linCls = cls(env, "android/widget/LinearLayout");
    jclass lpWinCls = cls(env, "android/view/WindowManager$LayoutParams");
    jclass vmCls = cls(env, "android/view/ViewManager");
    if (!ctxCls || !linCls || !lpWinCls || !vmCls) break;

    // densidad + ancho de pantalla
    jmethodID midGetRes = env->GetMethodID(ctxCls, "getResources", "()Landroid/content/res/Resources;");
    jobject res = midGetRes ? env->CallObjectMethod(act, midGetRes) : nullptr;
    jclass resCls = res ? cls(env, "android/content/res/Resources") : nullptr;
    jmethodID midGdm = resCls ? env->GetMethodID(resCls, "getDisplayMetrics", "()Landroid/util/DisplayMetrics;") : nullptr;
    jobject dm = midGdm ? env->CallObjectMethod(res, midGdm) : nullptr;
    jclass dmCls = dm ? cls(env, "android/util/DisplayMetrics") : nullptr;
    if (dmCls) {
      jfieldID fDen = env->GetFieldID(dmCls, "density", "F");
      jfieldID fWpx = env->GetFieldID(dmCls, "widthPixels", "I");
      if (fDen) gDensity = env->GetFloatField(dm, fDen);
      if (fWpx) gWidthPx = env->GetIntField(dm, fWpx);
    }
    if (gDensity < 0.5f) gDensity = 3.f;
    if (gWidthPx <= 0) gWidthPx = 1080;
    gPanelPx = dp(300); gMarginPx = dp(8); gTopPx = dp(88);
    gSmallW = dp(92); gSmallH = dp(46);

    // raíz: LinearLayout vertical + fondo redondeado
    jmethodID linCtor = env->GetMethodID(linCls, "<init>", "(Landroid/content/Context;)V");
    root = linCtor ? env->NewObject(linCls, linCtor, act) : nullptr;
    if (!root) { jerr(env, "LinearLayout()"); break; }
    env->CallVoidMethod(root, env->GetMethodID(linCls, "setOrientation", "(I)V"), 1 /*VERTICAL*/);
    env->CallVoidMethod(root, env->GetMethodID(linCls, "setPadding", "(IIII)V"), dp(12), dp(10), dp(12), dp(10));

    jclass gdCls = cls(env, "android/graphics/drawable/GradientDrawable");
    if (gdCls) {
      jmethodID gdCtor = env->GetMethodID(gdCls, "<init>", "()V");
      jobject gd = gdCtor ? env->NewObject(gdCls, gdCtor) : nullptr;
      if (gd) {
        env->CallVoidMethod(gd, env->GetMethodID(gdCls, "setColor", "(I)V"), static_cast<jint>(0xE6151720));
        env->CallVoidMethod(gd, env->GetMethodID(gdCls, "setCornerRadius", "(F)V"), 14.f * gDensity);
        jclass viewCls = cls(env, "android/view/View");
        env->CallVoidMethod(root, env->GetMethodID(viewCls, "setBackground", "(Landroid/graphics/drawable/Drawable;)V"), gd);
      }
    }

    const int MP = -1 /*MATCH_PARENT*/, WC = -2 /*WRAP_CONTENT*/;
    auto addCaption = [&](const char* t) { addChild(env, root, makeText(env, act, t, 12.f, static_cast<jint>(0xFFB8C0D9)), MP, WC); };
    auto addCheck = [&](const char* t, bool on) -> jobject {
      jobject v = makeCheck(env, act, t, on);
      addChild(env, root, v, MP, WC);
      return v;
    };
    auto addSeek = [&](int max, int prog) -> jobject {
      jobject v = makeSeek(env, act, max, prog);
      addChild(env, root, v, MP, WC);
      return v;
    };

    addChild(env, root, makeText(env, act, "BSDodge", 17.f, static_cast<jint>(0xFFFFFFFF)), MP, WC);

    gCbDodge = env->NewGlobalRef(addCheck("Autododge", c0.autododge));
    gCbAim   = env->NewGlobalRef(addCheck("Auto-aim predictivo", c0.aim));
    gCbXray  = env->NewGlobalRef(addCheck("Xray (TODO)", c0.xray));
    gCbKill  = env->NewGlobalRef(addCheck("Kill aura (TODO)", c0.killaura));

    addCaption("Suavizado (0 = seco · 1 = joystick)");
    gSbSmooth = env->NewGlobalRef(addSeek(100, static_cast<int>(c0.smooth * 100.f + 0.5f)));

    addCaption("Lookahead 0.1 - 1.0 s");
    gSbLook = env->NewGlobalRef(addSeek(90, static_cast<int>((c0.lookahead - 0.1f) * 100.f + 0.5f)));

    addCaption("Alcance auto-aim 0.4 - 2.0");
    gSbRange = env->NewGlobalRef(addSeek(160, static_cast<int>((c0.range - 0.4f) * 100.f + 0.5f)));

    addCaption("Ping comp 0 - 0.15 s");
    gSbPing = env->NewGlobalRef(addSeek(15, static_cast<int>(c0.pingComp * 100.f + 0.5f)));

    gCbHide = env->NewGlobalRef(addCheck("Ocultar panel", false));

    // ventana
    jmethodID midGetSys = env->GetMethodID(ctxCls, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;");
    jobject wm = midGetSys ? env->CallObjectMethod(act, midGetSys, env->NewStringUTF("window")) : nullptr;
    if (!wm) { jerr(env, "getSystemService(window)"); break; }

    jmethodID lpCtor = env->GetMethodID(lpWinCls, "<init>", "(IIIII)V");
    lp = lpCtor ? env->NewObject(lpWinCls, lpCtor,
                                 gPanelPx, WC,
                                 2 /*TYPE_APPLICATION*/,
                                 8 /*FLAG_NOT_FOCUSABLE*/ | 32 /*FLAG_NOT_TOUCH_MODAL*/,
                                 -3 /*PixelFormat.TRANSLUCENT*/) : nullptr;
    if (!lp) { jerr(env, "WindowManager.LayoutParams()"); break; }
    env->SetIntField(lp, env->GetFieldID(lpWinCls, "gravity", "I"), 0x30 | 0x03 /*TOP|LEFT*/);
    env->SetIntField(lp, env->GetFieldID(lpWinCls, "x", "I"), gWidthPx - gPanelPx - gMarginPx);
    env->SetIntField(lp, env->GetFieldID(lpWinCls, "y", "I"), gTopPx);
    jobject tok = getWindowToken(env, act);
    if (tok) env->SetObjectField(lp, env->GetFieldID(lpWinCls, "token", "Ljava/lang/IBinder;"), tok);

    jmethodID addView = env->GetMethodID(vmCls, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V");
    if (!addView) { jerr(env, "ViewManager.addView id"); break; }
    env->CallVoidMethod(wm, addView, root, lp);
    if (env->ExceptionCheck()) { jerr(env, "WindowManager.addView"); break; }

    // ids para el polling (globales)
    jclass cbCls = cls(env, "android/widget/CompoundButton");
    jclass pbCls = cls(env, "android/widget/ProgressBar");
    if (!cbCls || !pbCls) break;
    gMidIsChecked = env->GetMethodID(cbCls, "isChecked", "()Z");
    gMidGetProgress = env->GetMethodID(pbCls, "getProgress", "()I");
    gMidUpdateLayout = env->GetMethodID(vmCls, "updateViewLayout", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V");
    if (!gMidIsChecked || !gMidGetProgress || !gMidUpdateLayout) { jerr(env, "ids del polling"); break; }

    gAct  = env->NewGlobalRef(act);
    gWm   = env->NewGlobalRef(wm);
    gRoot = env->NewGlobalRef(root);
    gLp   = env->NewGlobalRef(lp);
    ok = true;
  } while (false);

  env->PopLocalFrame(nullptr);
  return ok;
}

void* menuThreadProc(void*) {
  if (!ensureVm()) { LOGE("menu: no encontre JavaVM (libart)"); return nullptr; }
  JNIEnv* env = attachEnv();
  if (!env) { LOGE("menu: no pude attachar JNIEnv"); return nullptr; }

  jobject act = nullptr;
  for (int i = 0; i < 90 && !act; ++i) {
    act = findActivity(env);
    if (!act) usleep(500 * 1000);
  }
  if (!act) { LOGE("menu: Activity no encontrada"); return nullptr; }

  // ruta de config: filesDir/bsd.cfg del juego
  if (env->PushLocalFrame(32) == 0) {
    jclass ctxCls = cls(env, "android/content/Context");
    jmethodID midFiles = ctxCls ? env->GetMethodID(ctxCls, "getFilesDir", "()Ljava/io/File;") : nullptr;
    jobject dir = midFiles ? env->CallObjectMethod(act, midFiles) : nullptr;
    jclass fileCls = dir ? cls(env, "java/io/File") : nullptr;
    jmethodID getAbs = fileCls ? env->GetMethodID(fileCls, "getAbsolutePath", "()Ljava/lang/String;") : nullptr;
    jstring js = getAbs ? static_cast<jstring>(env->CallObjectMethod(dir, getAbs)) : nullptr;
    if (js) {
      const char* p = env->GetStringUTFChars(js, nullptr);
      if (p) {
        snprintf(gCfgPath, sizeof gCfgPath, "%s/bsd.cfg", p);
        env->ReleaseStringUTFChars(js, p);
      }
    }
    jerr(env, "getFilesDir");
    env->PopLocalFrame(nullptr);
  }
  if (gCfgPath[0]) { cfgLoad(gCfgPath); LOGI("config: %s", gCfgPath); }

  jclass looperCls = cls(env, "android/os/Looper");
  if (!looperCls) return nullptr;
  env->CallStaticVoidMethod(looperCls, env->GetStaticMethodID(looperCls, "prepare", "()V"));
  jerr(env, "Looper.prepare");

  if (!buildMenu(env, act)) { LOGE("menu: no se pudo crear (el mod sigue activo)"); return nullptr; }
  gBuilt.store(true, std::memory_order_release);
  LOGI("menu creado (panel BSDodge)");

  env->CallStaticVoidMethod(looperCls, env->GetStaticMethodID(looperCls, "loop", "()V"));
  return nullptr;
}

} // namespace

void menuStart() {
  static bool started = false;
  if (started) return;
  started = true;
  pthread_t t;
  if (pthread_create(&t, nullptr, menuThreadProc, nullptr) == 0) pthread_detach(t);
  else LOGE("menu: pthread_create fallo");
}

void menuPoll() {
  if (!gBuilt.load(std::memory_order_acquire)) return;
  if (!ensureVm()) return;
  JNIEnv* env = attachEnv();
  if (!env) return;
  if (env->PushLocalFrame(16) < 0) return;

  Config& c = cfg();
  bool dirty = false;

  auto chk = [&](jobject v, bool& dst) {
    if (!v || !gMidIsChecked) return;
    const bool now = env->CallBooleanMethod(v, gMidIsChecked) != 0;
    if (now != dst) { dst = now; dirty = true; }
  };
  chk(gCbDodge, c.autododge);
  chk(gCbAim,   c.aim);
  chk(gCbXray,  c.xray);
  chk(gCbKill,  c.killaura);

  const int ps = (gSbSmooth && gMidGetProgress) ? env->CallIntMethod(gSbSmooth, gMidGetProgress) : 55;
  const int pl = (gSbLook   && gMidGetProgress) ? env->CallIntMethod(gSbLook,   gMidGetProgress) : 35;
  const int pr = (gSbRange  && gMidGetProgress) ? env->CallIntMethod(gSbRange,  gMidGetProgress) : 60;
  const int pp = (gSbPing   && gMidGetProgress) ? env->CallIntMethod(gSbPing,   gMidGetProgress) : 3;

  if (ps != gLastSmooth) { gLastSmooth = ps; c.smooth = ps / 100.f; dirty = true; }
  if (pl != gLastLook)   { gLastLook = pl;   c.lookahead = 0.1f + pl / 100.f; dirty = true; }
  if (pr != gLastRange)  { gLastRange = pr;  c.range = 0.4f + pr / 100.f; dirty = true; }
  if (pp != gLastPing)   { gLastPing = pp;   c.pingComp = pp / 100.f; dirty = true; }

  if (dirty) {
    LOGI("cfg autododge=%d aim=%d smooth=%.2f look=%.2f range=%.2f ping=%.2f",
         c.autododge, c.aim, c.smooth, c.lookahead, c.range, c.pingComp);
    if (gCfgPath[0]) cfgSave(gCfgPath);
  }

  if (gCbHide && gMidIsChecked) {
    const bool hide = env->CallBooleanMethod(gCbHide, gMidIsChecked) != 0;
    if (hide != gCollapsed) { gCollapsed = hide; applyCollapse(env, hide); }
  }
  jerr(env, "menuPoll");
  env->PopLocalFrame(nullptr);
}
