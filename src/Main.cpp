// ─────────────────────────────────────────────────────────────────────────────
//  BSDodge Android — constructor + loop 30 Hz + lógica (autododge / auto-aim).
//  Es el mismo Tweak.mm de iOS pero con pthread en vez de NSTimer y un panel
//  flotante por JNI (JniMenu.cpp) en vez de UIKit.
// ─────────────────────────────────────────────────────────────────────────────
#include <pthread.h>
#include <unistd.h>
#include <ctime>
#include <cmath>
#include <vector>
#include <unordered_map>

#include "Log.hpp"
#include "IL2CPP.hpp"
#include "Dodge.hpp"
#include "Offsets.hpp"
#include "Config.hpp"
#include "JniMenu.hpp"

// ═══════════════════════════════════════════════════════════════════════════
//  Estado resuelto una vez (por nombre, ver Offsets.hpp)
// ═══════════════════════════════════════════════════════════════════════════
struct State {
  bool ready = false;
  double lastTry = 0;
  Il2CppClass* playerCls = nullptr;
  Il2CppClass* battleCls = nullptr;
  Il2CppClass* shotCls   = nullptr;
  // Player
  size_t pPos = 0, pMove = 0, pAim = 0, pTeam = 0, pHp = 0;
  // Battle
  size_t bMe = 0, bPlayers = 0, bShots = 0;
  // Projectile
  size_t prPos = 0, prVel = 0, prRad = 0, prTeam = 0, prAlive = 0;
};
static State S;

struct Track { V2 pos{}; double t = 0; };
static std::unordered_map<void*, Track> gTracks;

static double nowSec() {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static bool resolveAll() {
  S.lastTry = nowSec();
  if (!il2::api().ok) return false;   // libil2cpp todavía no exportó los il2cpp_*
  S.playerCls = il2::findClass(N_PLAYER_NS, N_PLAYER);
  S.battleCls = il2::findClass(N_BATTLE_NS, N_BATTLE);
  if (!S.playerCls || !S.battleCls) {
    static int tries = 0;
    if ((tries++ % 5) == 0)   // no spamear: 1 aviso cada ~10 s
      LOGW("clase no encontrada (%s / %s): revisa Offsets.hpp", N_PLAYER, N_BATTLE);
    return false;
  }
  S.pPos  = il2::fieldOffset(S.playerCls, N_POS);
  S.pMove = il2::fieldOffset(S.playerCls, N_MOVE);
  S.pAim  = (N_AIM && *N_AIM) ? il2::fieldOffset(S.playerCls, N_AIM) : 0;
  S.pTeam = il2::fieldOffset(S.playerCls, N_TEAM);
  S.pHp   = il2::fieldOffset(S.playerCls, N_HP);

  S.bMe      = il2::fieldOffset(S.battleCls, N_ME);
  S.bPlayers = (N_PLAYERS && *N_PLAYERS) ? il2::fieldOffset(S.battleCls, N_PLAYERS) : 0;
  S.bShots   = (N_SHOTS && *N_SHOTS) ? il2::fieldOffset(S.battleCls, N_SHOTS) : 0;

  if (S.bShots) {
    S.shotCls = il2::findClass(N_SHOT_NS, N_SHOT);
    if (S.shotCls) {
      S.prPos   = il2::fieldOffset(S.shotCls, N_SHOT_POS);
      S.prVel   = (N_SHOT_VEL && *N_SHOT_VEL) ? il2::fieldOffset(S.shotCls, N_SHOT_VEL) : 0;
      S.prRad   = (N_SHOT_RAD && *N_SHOT_RAD) ? il2::fieldOffset(S.shotCls, N_SHOT_RAD) : 0;
      S.prTeam  = (N_SHOT_TEAM && *N_SHOT_TEAM) ? il2::fieldOffset(S.shotCls, N_SHOT_TEAM) : 0;
      S.prAlive = (N_SHOT_ALIVE && *N_SHOT_ALIVE) ? il2::fieldOffset(S.shotCls, N_SHOT_ALIVE) : 0;
    }
  }

  S.ready = S.pPos && S.pMove && S.bMe;
  if (S.ready)
    LOGI("layout OK  pos=%zu move=%zu me=%zu players=%zu shots=%zu",
         S.pPos, S.pMove, S.bMe, S.bPlayers, S.bShots);
  else
    LOGW("layout incompleto  pos=%zu move=%zu me=%zu", S.pPos, S.pMove, S.bMe);
  return S.ready;
}

// Fuente de la instancia de batalla.
static void* battleInstance() {
  void* b = nullptr;
  if (N_BATTLE_INST && *N_BATTLE_INST) il2::staticPtr(S.battleCls, N_BATTLE_INST, &b);
  // TODO: si tu dump no tiene singleton estático, resolvé acá la fuente real
  // (otra clase con singleton, GameManager.instance, hook al update, etc.).
  return b;
}

// List<T> de IL2CPP: _items en +0x10, _size (int) en +0x18, array data en +0x20.
static int readList(void* list, void*** outItems) {
  if (!list) return 0;
  void* items = il2::read<void*>(list, 0x10);
  int sz = il2::read<int>(list, 0x18);
  if (!items || sz <= 0 || sz > 64) return 0;
  *outItems = reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(items) + 0x20);
  return sz;
}

struct PlayerEnt { void* obj = nullptr; V2 pos{}, vel{}; int team = 0; float hp = 0; bool alive = false; };

static std::vector<PlayerEnt> readPlayers(void* battle, int myTeam) {
  (void)myTeam;
  std::vector<PlayerEnt> out;
  if (!S.bPlayers) return out;
  void** data = nullptr;
  int sz = readList(il2::read<void*>(battle, S.bPlayers), &data);
  const double now = nowSec();
  for (int i = 0; i < sz; ++i) {
    void* p = data[i];
    if (!p) continue;
    PlayerEnt e;
    e.obj  = p;
    e.pos  = { il2::read<float>(p, S.pPos), il2::read<float>(p, S.pPos + 4) };
    e.team = S.pTeam ? il2::read<int>(p, S.pTeam) : 0;
    e.hp   = S.pHp ? il2::read<float>(p, S.pHp) : 1.f;
    e.alive = e.hp > 0.f;
    auto& tr = gTracks[p];
    const double dt = now - tr.t;
    if (tr.t > 0 && dt > 0.005 && dt < 0.5) e.vel = (e.pos - tr.pos) * (float)(1.0 / dt);
    tr.pos = e.pos;
    tr.t = now;
    if (e.alive) out.push_back(e);
  }
  return out;
}

static std::vector<Shot> readShots(void* battle, int myTeam) {
  std::vector<Shot> out;
  if (!S.bShots || !S.prPos) return out;
  void** data = nullptr;
  int sz = readList(il2::read<void*>(battle, S.bShots), &data);
  for (int i = 0; i < sz; ++i) {
    void* p = data[i];
    if (!p) continue;
    if (S.prAlive && il2::read<uint8_t>(p, S.prAlive) == 0) continue;
    if (S.prTeam && il2::read<int>(p, S.prTeam) == myTeam) continue;
    Shot s;
    s.pos = { il2::read<float>(p, S.prPos), il2::read<float>(p, S.prPos + 4) };
    if (S.prVel) s.vel = { il2::read<float>(p, S.prVel), il2::read<float>(p, S.prVel + 4) };
    if (S.prRad) {
      const float r = il2::read<float>(p, S.prRad);
      if (r > 0.f && r < 5.f) s.radius = r;
    }
    out.push_back(s);
  }
  return out;
}

static void battleTick() {
  if (!S.ready) {
    if (nowSec() - S.lastTry > 2.0) resolveAll();
    return;
  }
  const Config& C = cfg();
  void* battle = battleInstance();
  if (!battle) return;
  void* me = il2::read<void*>(battle, S.bMe);
  if (!me) return;

  const V2 pos     = { il2::read<float>(me, S.pPos),  il2::read<float>(me, S.pPos + 4)  };
  const V2 cur     = { il2::read<float>(me, S.pMove), il2::read<float>(me, S.pMove + 4) };
  const int myTeam = S.pTeam ? il2::read<int>(me, S.pTeam) : 0;

  // ── AUTODODGE ──────────────────────────────────────────────────────────────
  if (C.autododge) {
    const std::vector<Shot> shots = readShots(battle, myTeam);
    Params P;
    P.speed = DEFAULT_SPEED;
    P.lookahead = C.lookahead;
    P.smooth = C.smooth;
    P.pingComp = C.pingComp;
    P.selfRadius = SELF_RADIUS;
    Walk w{};   // w.free = &walkable; w.goal = ...; w.goalWeight = 0.2f; (opcional)
    const V2 mv = solve(P, pos, cur, shots, w);
    il2::write<float>(me, S.pMove, mv.x);
    il2::write<float>(me, S.pMove + 4, mv.y);
  }

  // ── AUTO-AIM PREDICTIVO ───────────────────────────────────────────────────
  if (C.aim && S.pAim) {
    const std::vector<PlayerEnt> pls = readPlayers(battle, myTeam);
    const PlayerEnt* tgt = nullptr;
    float best = 1e9f;
    for (const PlayerEnt& e : pls) {
      if (e.obj == me || (S.pTeam && e.team == myTeam)) continue;
      const float d = len(e.pos - pos);
      if (d < best && d <= 9.0f * C.range) { best = d; tgt = &e; }
    }
    if (tgt) {
      const V2 aimAt = predictAim(pos, tgt->pos, tgt->vel, PROJ_SPEED);
      const V2 dir = norm(aimAt - pos);
      il2::write<float>(me, S.pAim, dir.x);
      il2::write<float>(me, S.pAim + 4, dir.y);
    }
  }

  // TODO xray / killaura: ver README (mismos ganchos que en iOS)
}

// ═══════════════════════════════════════════════════════════════════════════
//  Hilo del loop a 30 Hz (+ polling del panel ~10 Hz)
// ═══════════════════════════════════════════════════════════════════════════
static void* tickLoop(void*) {
  usleep(250 * 1000);   // deja terminar el constructor/dlopen
  int n = 0;
  for (;;) {
    battleTick();
    if ((++n % 3) == 0) menuPoll();
    usleep(33 * 1000);
  }
  return nullptr;
}

__attribute__((constructor))
static void BSDodgeInit() {
  LOGI("libBSDodge cargada");
  menuStart();
  pthread_t t;
  if (pthread_create(&t, nullptr, tickLoop, nullptr) == 0) pthread_detach(t);
  else LOGE("pthread_create (tickLoop) fallo");
}
