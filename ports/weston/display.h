/* dreamyOS console ioctls, shared with bsd/dev/i386/km.c. */
#ifndef DREAMY_DISPLAY_H
#define DREAMY_DISPLAY_H
struct dreamy_screen { unsigned width, height; };
struct dreamy_frame { unsigned long pixels; unsigned width, height; };
struct dreamy_mouse { int x, y; unsigned buttons, seen; };
struct dreamy_rect { struct dreamy_frame frame; unsigned x, y; };
struct dreamy_pointer { struct dreamy_mouse mouse; unsigned wheel; };
#define DREAMY_RECT    0x80184405u
#define DREAMY_POINTER 0x40144406u
#define DREAMY_MOUSE  0x40104404u
#define DREAMY_SCREEN 0x40084401u
#define DREAMY_BLIT   0x80104402u
#define DREAMY_TEXT   0x20004403u
#endif
