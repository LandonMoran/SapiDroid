#include "../../main/cpp/anna/anna_dec_wmav.c"
#include <assert.h>

int main(void)
{
    anna_decoder d = {0};
    wv_dec wd;
    uint8_t fmt[64] = {0};
    uint8_t packet[450];
    int16_t pcm[WV_SFRAME * 64];
    int16_t sample = 123;

    assert(anna_decoder_read(NULL, 0, 1, &sample) == -1);
    assert(anna_decoder_read(&d, -1, 1, &sample) == -1);
    assert(anna_decoder_read(&d, 0, -1, &sample) == -1);
    assert(anna_decoder_read(&d, 0, 1, NULL) == -1);
    assert(anna_decoder_read(&d, 0, 0, &sample) == 0);
    assert(sample == 123);

    /* A malformed packet header must stop at the packet end instead of reading past it. */
    memset(&wd, 0, sizeof wd);
    codec_init(&wd, fmt);
    memset(packet, 0xff, sizeof packet);
    assert(decode_packet(&wd, packet, (int)sizeof packet, pcm, (int)(sizeof pcm / sizeof pcm[0])) < 0);
    for (int len = 0; len < 8; len++)
        assert(decode_packet(&wd, packet, len, pcm, (int)(sizeof pcm / sizeof pcm[0])) < 0);
    assert(decode_packet(NULL, packet, 450, pcm, 30720) < 0);
    assert(decode_packet(&wd, NULL, 450, pcm, 30720) < 0);
    return 0;
}
