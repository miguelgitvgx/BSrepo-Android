#pragma once
// Configuración persistente (archivo de texto en filesDir/bsd.cfg del juego).
#include <cstdio>
#include <cstring>

struct Config {
  bool autododge = true;
  bool aim = false;
  bool xray = false;
  bool killaura = false;
  float smooth = 0.55f;
  float lookahead = 0.45f;
  float range = 1.0f;
  float pingComp = 0.03f;
};

inline Config& cfg() { static Config c; return c; }

inline void cfgLoad(const char* path) {
  if (!path || !*path) return;
  FILE* f = fopen(path, "r");
  if (!f) return;
  Config& c = cfg();
  char key[32];
  float v = 0.f;
  while (fscanf(f, "%31[^=]=%f\n", key, &v) == 2) {
    if      (!strcmp(key, "autododge")) c.autododge = v != 0.f;
    else if (!strcmp(key, "aim"))       c.aim       = v != 0.f;
    else if (!strcmp(key, "xray"))      c.xray      = v != 0.f;
    else if (!strcmp(key, "killaura"))  c.killaura  = v != 0.f;
    else if (!strcmp(key, "smooth"))    c.smooth    = v;
    else if (!strcmp(key, "lookahead")) c.lookahead = v;
    else if (!strcmp(key, "range"))     c.range     = v;
    else if (!strcmp(key, "ping"))      c.pingComp  = v;
  }
  fclose(f);
}

inline void cfgSave(const char* path) {
  if (!path || !*path) return;
  FILE* f = fopen(path, "w");
  if (!f) return;
  const Config& c = cfg();
  fprintf(f, "autododge=%d\naim=%d\nxray=%d\nkillaura=%d\n"
             "smooth=%.4f\nlookahead=%.4f\nrange=%.4f\nping=%.4f\n",
          c.autododge ? 1 : 0, c.aim ? 1 : 0, c.xray ? 1 : 0, c.killaura ? 1 : 0,
          c.smooth, c.lookahead, c.range, c.pingComp);
  fclose(f);
}
