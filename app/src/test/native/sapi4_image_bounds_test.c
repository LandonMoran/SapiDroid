#define _POSIX_C_SOURCE 200809L
/* A truncated or malformed msttssyn.dll image must fail cleanly, not read past the file. */
#include "../../main/cpp/sapi4/port/dllimage.c"
#include <assert.h>
#include <unistd.h>

int main(void) {
    char path[] = "/tmp/sapi4_img_XXXXXX";
    int fd = mkstemp(path);
    static const uint8_t short_file[] = { 'M', 'Z', 0, 0 };
    static DllBlobSection bad_sec = { 0xfffffff0u, 16, short_file };
    static const uint32_t bad_slots[] = { 0xfffffff0u };
    DllBlob bad_blob = { 4096, 1, &bad_sec, 1, bad_slots };
    int ok;
    assert(fd >= 0);
    assert(write(fd, short_file, sizeof short_file) == (ssize_t)sizeof short_file);
    close(fd);
    ok = dll_image_load(path);
    unlink(path);
    assert(ok == 0);
    assert(dll_image_use(&bad_blob) == 0);
    return 0;
}
