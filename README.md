# BSDodge Android — de 0 a APK instalado en 6 pasos

Mismo mod que la versión iOS pero para Android: **`libBSDodge.so`** inyectada en
el APK de Brawl Stars + **panel flotante nativo** (WindowManager + CheckBox/SeekBar
por JNI, cero Java en el proyecto) con **autododge**, **auto-aim predictivo** y
sliders de perfil. La lógica (`Dodge.hpp`), el resolver IL2CPP (`IL2CPP.hpp`) y
los nombres a completar (`Offsets.hpp`) son **idénticos** a la versión iOS.

```
bsdodge-android/
├── build.sh                 # compila out/libBSDodge.so con NDK (sin Gradle/Studio)
├── src/
│   ├── Offsets.hpp          # ◀ ÚNICO archivo que editás con tu dump.cs
│   ├── IL2CPP.hpp           # resolver il2cpp_* por dlsym (libil2cpp.so)
│   ├── Dodge.hpp            # lógica pura solve() + predictAim() (igual que iOS)
│   ├── Config.hpp           # config persiste en filesDir/bsd.cfg
│   ├── Log.hpp              # logcat tag "BSDodge"
│   ├── JniMenu.hpp/.cpp     # panel flotante por JNI (window + polling de widgets)
│   └── Main.cpp             # constructor + hilo 30 Hz + battleTick (autododge/aim)
├── scripts/
│   ├── setup_wsl.sh         # WSL/Ubuntu: NDK r27c + patchelf + zipalign + apksigner + keytool
│   ├── make_keystore.sh     # crea bsd.keystore (firma; guardala para updates)
│   └── patch_apk.py         # inyecta .so + patchelf --add-needed + zipalign + apksigner
├── .github/workflows/build.yml   # Actions: compila .so (y APK si le pasás apk_url)
└── out/libBSDodge.so        # ya compilado (arm64-v8a, ~343 KB)
```

---

## Paso 0 — Consola (Windows)

Todo el laboratorio corre en **WSL2 Ubuntu** (lo mismo que te dije para iOS):

```powershell
wsl --install -d Ubuntu
```

Reiniciá si lo pide y abrí **Ubuntu** desde el menú Inicio. Tu carpeta del proyecto
se ve desde WSL como `/mnt/c/...`.

## Paso 1 — Dependencias (una sola vez, ~2–3 min)

```bash
cd ~/bsdodge-android        # (o donde hayas descomprimido el zip)
bash scripts/setup_wsl.sh
```

Instala con apt: `patchelf`, `zipalign`, `apksigner`, `keytool` (openjdk-17-jre-headless)
y descarga el **NDK r27c** (~660 MB) en `~/android-ndk-r27c`. Al final imprime las versiones.

## Paso 2 — Compilar (5 segundos)

```bash
bash build.sh
# → out/libBSDodge.so   (arm64-v8a, ELF aarch64, -z max-page-size=16384)
```

## Paso 3 — Conseguir el APK de Brawl Stars

Necesitás la versión actual de **arm64-v8a** (cualquier teléfono moderno):

- **APKMirror**: buscá `Brawl Stars` → versión actual → si hay una variante **APK**,
  elegí esa (arm64-v8a). Si todas dicen **BUNDLE** (lo habitual), bajá la de
  **arm64-v8a** — para teléfonos modernos **27 S** (arm64-v8a solo, Android 10+, 480–640dpi)
  o **28 S** (arm64 + armv7, 480–640dpi). El archivo baja como `.apkm`: `patch_apk.py`
  lo acepta igual y une los splits solo con **APKEditor** (Java; `setup_wsl.sh` ya lo instala).
- O de tu propio teléfono: `adb shell pm path com.supercell.brawlstars` → si ves un solo
  `base.apk` con todo adentro, ese sirve; si ves `split_config.arm64_v8a.apk` y demás,
  es bundle → bajate el `.apkm` de APKMirror (el script lo une solo) o armá un zip con
  los splits + `base.apk` (extensión `.apkm`) y usalo como entrada.

Copiá el APK a la carpeta del proyecto (desde Windows):

```bash
cp /mnt/c/Users/<TU_USUARIO>/Downloads/BrawlStars.apk ~/bsdodge-android/
```

## Paso 4 — Parchear y firmar (10 segundos)

```bash
bash scripts/make_keystore.sh          # crea bsd.keystore si falta (el zip ya trae uno: alias bsd / pass bsdodge123)
python3 scripts/patch_apk.py BrawlStars.apk out/libBSDodge.so out/BSDodge.apk
# o con bundle de APKMirror:
python3 scripts/patch_apk.py BrawlStars.apkm out/libBSDodge.so out/BSDodge.apk
```

Esto hace, en orden:

0. Si la entrada es `.apkm`/`.xapk` (bundle), la une en un APK único con APKEditor
   (se descarga solo a `~/.cache/bsdodge/` si falta; requiere `java`).
1. Agrega `lib/arm64-v8a/libBSDodge.so` al APK (comprimida `STORED`, 755).
2. `patchelf --add-needed libBSDodge.so` al primero de
   `libmain.so → libunity.so → libil2cpp.so` que exista → el linker de Android carga la dylib
   al arrancar el juego. (Verificá: `patchelf --print-needed` muestra `libBSDodge.so`.)
3. Re-zipea todo conservando el tipo de compresión de cada entrada y **borra las firmas viejas**.
4. `zipalign -P 16 4` (páginas de .so de 16 KB; si tu zipalign es viejo: `-p 4`).
5. Firma con **apksigner** (v2+v3, la misma identidad para cada update si guardás `bsd.keystore`)
   y verifica (`apksigner verify --print-certs`).

Salida esperada: `LISTO -> out/BSDodge.apk (… MB, sha256 …)`.

## Paso 5 — Instalar en el teléfono

1. **Desinstalá Brawl Stars** (la firmás vos ahora, no Supercell → la de Play Store no se
   puede actualizar encima). Tu cuenta NO se pierde: entrá con **Supercell ID** después.
2. Copiá `out/BSDodge.apk` al celular (carpeta compartida de Windows) o por ADB:
   `adb install -r out/BSDodge.apk` (desde WSL: usá `adb.exe` si lo tenés en Windows,
   o `sudo apt install android-tools-adb`).
3. Abrí el APK en el teléfono → permitir "instalar apps desconocidas" → Instalar → Abrir.

## Paso 6 — Verificar que cargó

- En el juego, arriba a la derecha: botón/panel **BSDodge** (300 dp de ancho).
  Checkboxes: *Autododge*, *Auto-aim predictivo*, *Xray (TODO)*, *Kill aura (TODO)*;
  sliders: *Suavizado*, *Lookahead*, *Alcance*, *Ping comp*; *Ocultar panel* lo colapsa a 92×46 dp.
- Logs (opcional): `adb logcat -s BSDodge` (o en Windows `adb.exe logcat -s BSDodge`):

```
BSDodge: libBSDodge cargada
BSDodge: menu creado (panel BSDodge)
BSDodge: config: /data/user/0/com.supercell.brawlstars/files/bsd.cfg
BSDodge: clase no encontrada (Player / Battle): revisa Offsets.hpp   ← esperado hasta el Paso 7
```

Mientras no completes `Offsets.hpp`, el mod **no toca nada** (las funciones quedan dormidas).
Los toggles/sliders igual se guardan en `bsd.cfg` (persisten al reabrir).

## Paso 7 — Completar `src/Offsets.hpp` con TU dump (acá se activa)

1. Sacá los dos binarios del APK:

```bash
mkdir -p dump && cd dump
unzip -j ../BrawlStars.apk lib/arm64-v8a/libil2cpp.so "assets/bin/Data/Managed/Metadata/global-metadata.dat"
cd ..
```
2. Corré **[Il2CppDumper](https://github.com/Perfare/Il2CppDumper)** (Windows, consola):
   `Il2CppDumper.exe dump/libil2cpp.so dump/global-metadata.dat out_dump` → te da `dump.cs` + `script.json`.
3. En `dump.cs`, buscá las clases de la partida (Ctrl+F por `Player`, `Battle`, `Projectile`…)
   y copiá **exactamente** los nombres de clase y campo:

| Constante en Offsets.hpp | Qué es | Ejemplo de qué buscar en dump.cs |
|---|---|---|
| `N_PLAYER_NS / N_PLAYER` | clase de jugador/entidad | `class Player` o `BattlePlayer` |
| `N_POS / N_MOVE / N_AIM` | campos `Vector2` (`x` en +0, `y` en +4) | pos, moveInput, aimInput |
| `N_TEAM / N_HP` | int / float | team, hp |
| `N_BATTLE_NS / N_BATTLE` | clase batalla/partida | `class Battle`, `GameManager`… |
| `N_BATTLE_INST` | campo **estático** con la instancia | `public static Battle _instance;` |
| `N_ME / N_PLAYERS / N_SHOTS` | campos de batalla | `localPlayer`, `List<Player>`, `List<Projectile>` |
| `N_SHOT_*` | campos del proyectil | pos, vel, radius, ownerTeam, active |

4. Recompilá y re-parcheá (la keystore ya existe → misma firma):
   `bash build.sh && python3 scripts/patch_apk.py BrawlStars.apk out/libBSDodge.so out/BSDodge.apk`
   → `adb install -r out/BSDodge.apk` (o el paso 5).
5. Log correcto ahora: `layout OK  pos=… move=… me=… players=… shots=…`.

> Si tu dump usa **otro nombre** para el singleton o para la lista de proyectiles, mirá los
> comentarios TODO en `src/Main.cpp` (`battleInstance()`, `readList()`): ahí se ajusta.

---

## Actualizar Brawl Stars (cada update)

1. Bajá el APK nuevo (Paso 3) → repetí Paso 4 → `adb install -r out/BSDodge.apk`.
2. Si Supercell renombra campos, volvé al Paso 7 (por eso `Offsets.hpp` es el único archivo a tocar).
3. **No guardes `bsd.keystore` en la basura**: con la misma firma, las actualizaciones instalan encima
   sin desinstalar.

## ¿Y sin WSL? GitHub Actions

1. Subí esta carpeta a un repo (público va perfecto).
2. `Actions` → run **build-android** → artifact **bsdodge-android** → bajás `libBSDodge.so`.
3. Para que además parchee y firme: `Actions → Run workflow` y pegá `apk_url`
   (link directo al .apk o .apkm, ej. de APKMirror/APKPure) → el artifact trae `out/BSDodge.apk` listo.
   *(Es lo mismo que los pasos 1-4, pero hecho en un runner Ubuntu.)*

## Problemas comunes

| Síntoma | Causa / arreglo |
|---|---|
| `App not installed` / "no se instaló" | quedó la versión de Play Store (firma distinta): desinstalala primero |
| "Análisis del paquete" / parse error | APK incompleto al copiar: re-copiá; si bajaste un .apkm usá el `patch_apk.py` nuevo (une splits solo) |
| El panel no aparece | `adb logcat -s BSDodge`: mirá si dice `menu: Activity no encontrada` o `WindowManager.addView` — mandame el log |
| `clase no encontrada (Player / Battle)` | falta el Paso 7 (nombres de tu dump.cs) |
| `layout incompleto pix=0 …` | algún nombre de campo está mal en `Offsets.hpp` |
| El juego crashea al abrir | `adb logcat` → buscá `libBSDodge` / `dlopen failed` / `FATAL EXCEPTION`; corré `python3 scripts/align16.py out/BSDodge.apk out/BSDodge16.apk` e instalá ese (deja TODAS las .so sin comprimir —si estaban DEFLATED las descomprime— y alineadas a 16 KB, lo que pide Android 15/16 con `extractNativeLibs=false`); si sigue, probá un APK de control sin mod para saber si es el merge o la inyección |
| Play Store dice que hay actualización | normal: tu APK está fuera de Play Store; no actualices desde ahí |
| El juego detecta "modificación" | sin garantías: usá cuenta secundaria y perfil legit (igual que en iOS) |
| `clang++: cannot execute binary file: Exec format error` (WSL 1) | bug de WSL 1 con el ELF del clang del NDK r25+ (segmentos PT_LOAD con distinta alineación): corré `python3 scripts/fix_wsl1_ndk.py` y reintentá `bash build.sh` (el `setup_wsl.sh` nuevo ya lo aplica solo) |

## Notas técnicas (por si querés tocar el código)

- **Inyección**: `DT_NEEDED libBSDodge.so` agregado a `libmain.so` (o sustituto).
  Al cargarse, corre el `__attribute__((constructor))` de `Main.cpp`: lanza el hilo
  del menú y el hilo del loop a 30 Hz (`usleep(33ms)`, `battleTick()` + `menuPoll()` cada 3 ticks).
- **Menú**: hilo propio con `Looper.prepare()` → `LinearLayout` (GradientDrawable redondeado)
  → `WindowManager.addView` con `TYPE_APPLICATION` + token del decor de la Activity
  (**no pide permiso SYSTEM_ALERT_WINDOW**). Widgets: `CheckBox` ×5 y `SeekBar` ×4.
  El loop lee los widgets con `isChecked()`/`getProgress()` (polling, sin listeners Java).
  *Ocultar panel* cambia `lp.width/height/x` y llama `ViewRootImpl.setLayoutParams` (thread-safe).
- **IL2CPP**: `dlopen("libil2cpp.so")` + `dlsym("il2cpp_domain_get"…)`; si falla, prueba
  `libunity.so / libmain.so / libg.so` y `RTLD_DEFAULT`.
