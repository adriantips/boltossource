#pragma once
#include <stdint.h>

#define ST_W 48
#define ST_H 48

enum {
    C_OPEN = 0,
    C_SAND,
    C_BRICK,
    C_PLASTER,
    C_CRATE,
    C_DOOR,
    C_COUNT
};

enum { F_DIRT = 0, F_SAND, F_CONCRETE, F_SITE_A, F_SITE_B, F_SPAWN_T, F_SPAWN_CT, F_COUNT };

enum { Z_NONE = 0, Z_SPAWN_T, Z_SPAWN_CT, Z_SITE_A, Z_SITE_B };

#define TEXW 64

extern uint8_t  st_cell[ST_H][ST_W];
extern uint8_t  st_floor[ST_H][ST_W];
extern uint8_t  st_zone[ST_H][ST_W];

void st_map_load(void);
int  st_solid(int cx, int cy);
int  st_solid_at(float x, float y);
int  st_los(float x0, float y0, float x1, float y1);
void st_flow_build(int gx, int gy, uint8_t *out);
int  st_flow_step(const uint8_t *field, int cx, int cy, int *nx, int *ny);
void st_zone_centre(int zone, float *x, float *y);

extern uint32_t *st_wall_tex[C_COUNT];

#define SPR_W 40
#define SPR_H 56
enum { SPR_VIEWS = 5, SPR_FRAMES = 3 };
extern uint32_t *st_ply_spr[2][SPR_VIEWS][SPR_FRAMES];

#define ITEM_W 24
#define ITEM_H 24
enum { IT_BOMB = 0, IT_WEAPON, IT_COUNT };
extern uint32_t *st_item_spr[IT_COUNT];

#define VIEW_W 160
#define VIEW_H 100
extern uint32_t *st_view_spr[16];

int  st_tex_init(void);
void st_tex_free(void);

enum {
    W_KNIFE = 0, W_GK9, W_M45, W_DE50, W_MP9, W_SG12, W_AR47, W_AR15C, W_BR338,
    W_COUNT
};
enum { WK_MELEE = 0, WK_PISTOL, WK_SMG, WK_SHOTGUN, WK_RIFLE, WK_SNIPER };

typedef struct {
    const char *name;
    const char *nick;
    int   price;
    int   kind;
    int   dmg;
    int   pellets;
    int   rpm;
    int   magsz;
    int   reserve;
    int   full_auto;
    int   armor_pen;
    int   reload_ms;
    float spread;
    float recoil;
    float falloff;
    int   kill_award;
} st_weapon;

extern const st_weapon st_weap[W_COUNT];

#define ST_MAX_ENT 12
#define BOMB_FUSE_MS   40000
#define PLANT_MS        3000
#define DEFUSE_MS       9500
#define DEFUSE_KIT_MS   4800
#define ROUND_MS      115000
#define FREEZE_MS       7000
#define HURT_FLASH_MS    450
#define CORPSE_MS       9000
#define HALF_ROUNDS        6

enum { T_SIDE = 0, CT_SIDE = 1 };

typedef struct {
    int   used, alive, bot;
    int   team;
    float x, y, ang;
    float vx, vy;
    int   hp, armor, helmet;
    int   money;
    int   wep;
    int   has[W_COUNT];
    int   mag[W_COUNT], res[W_COUNT];
    int   fire_cd, reload_cd, flash_ms;
    int   hurt_ms;
    int   corpse_ms;
    int   has_bomb, has_kit;
    int   kills, deaths;
    float recoil, bob;
    int   step_acc;
    int   skill;
    int   bstate, bcool, btarget, bsee;
    int   bgx, bgy;
    uint8_t *field;
    int   noise_ms;
    float nx, ny;
    char  name[16];
} st_ent;

enum { R_FREEZE = 0, R_LIVE, R_PLANTED, R_OVER };

typedef struct {
    st_ent ent[ST_MAX_ENT];
    int    nent;
    int    phase, phase_ms;
    int    round, score_t, score_ct;
    int    bomb_down, bomb_ms;
    int    bomb_loose;
    float  bomb_x, bomb_y;
    int    bomb_site;
    int    defusing, defuse_ms, defuser;
    int    planting, plant_ms;
    int    winner;
    int    swapped;
    int    use_held;
    const char *win_why;
    uint32_t seed;
} st_world;

extern st_world st_w;

void st_game_init(int bots_per_side, int skill);
void st_game_free(void);
void st_round_start(void);
void st_step(int dt_ms);
st_ent *st_you(void);

int  st_fire(st_ent *e);
void st_reload(st_ent *e);
void st_buy(st_ent *e, int wep);
int  st_can_buy(st_ent *e);
void st_switch(st_ent *e, int wep);
void st_buy_armor(st_ent *e, int helmet);
void st_move(st_ent *e, float dx, float dy);
void st_hurt(st_ent *victim, st_ent *by, int dmg, int headshot);

#define ST_MAX_FX 48
typedef struct { int ms; float x, y; int kind; } st_fx;
extern st_fx st_fx_list[ST_MAX_FX];
void st_fx_add(float x, float y, int kind);
enum { FX_BLOOD = 0, FX_SPARK, FX_SMOKE };

#define RW 320
#define RH 200
extern uint32_t st_frame[RW * RH];
void st_render(const st_ent *eye, float pitch, int zoomed);

enum { S_SHOT_PISTOL = 0, S_SHOT_RIFLE, S_SHOT_SNIPER, S_SHOT_SHOTGUN, S_KNIFE,
       S_RELOAD, S_STEP, S_HIT, S_DIE, S_BEEP, S_PLANT, S_DEFUSE, S_WIN, S_LOSE,
       S_BUY, S_EMPTY, S_COUNT };
int  st_sfx_init(void);
void st_sfx_free(void);
void st_sfx_play(int id, int vol, int pan);
void st_sfx_pump(void);
void st_sfx_silence(void);
