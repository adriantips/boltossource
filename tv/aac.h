#pragma once
#include <stdint.h>

/* AAC-LC decoder for YouTube audio: long and short blocks, M/S and intensity stereo, PNS,
 * TNS and pulses. No SBR or PS, so HE-AAC plays its LC core. */
typedef struct aac aac;

aac *aac_open(const uint8_t *asc, int asc_len);     /* AudioSpecificConfig */
void aac_close(aac *d);
int  aac_rate(const aac *d);
int  aac_channels(const aac *d);
/* Decode one access unit into out[2048] (1024 stereo frames). Returns the
 * frames written (1024), or -1 if the unit isn't one this decodes: out is
 * then silence, and the next unit decodes as normal. */
int  aac_decode(aac *d, const uint8_t *au, int len, int16_t *out);
/* After a seek: forget the overlap, so the old position isn't heard. */
void aac_reset(aac *d);
const char *aac_error(const aac *d);

/* ---- the tables (tv/aactab.c, made by tv/mkaactab.py) -------------------- */
extern const uint32_t aac_sf_code[121];
extern const uint8_t  aac_sf_bits[121];
extern const uint16_t *const aac_cb_code[11];
extern const uint8_t  *const aac_cb_bits[11];
extern const uint16_t aac_cb_size[11];
extern const uint8_t  aac_num_swb_1024[13], aac_num_swb_128[13];
extern const uint8_t  aac_tns_max_bands_1024[13], aac_tns_max_bands_128[13];
extern const uint16_t *const aac_swb_offset_1024[13];
extern const uint16_t *const aac_swb_offset_128[13];
extern const float    *const aac_tns_map[4];
