/* zb_sonic.h - the engine's embedded Sonic time-scale modifier (see zb_sonic.c). */
#ifndef ZB_SONIC_H
#define ZB_SONIC_H
typedef struct ZbSonic ZbSonic;
ZbSonic *zb_sonic_create(int samplerate);
void zb_sonic_free(ZbSonic *s);
void zb_sonic_set_speed(ZbSonic *s, float speed);
int zb_sonic_write(ZbSonic *s, const short *x, int n);    /* sonicWriteShortToStream; 0 ok, -1 OOM */
int zb_sonic_flush(ZbSonic *s);                            /* sonicFlushStream; 0 ok, -1 OOM */
int zb_sonic_available(const ZbSonic *s);
int zb_sonic_read(ZbSonic *s, short *dst, int max);        /* sonicReadShortFromStream */
#endif
