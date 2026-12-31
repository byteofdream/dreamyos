/* Input backend for the single-output dreamyOS module, using the XNU console. */
#include <errno.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <libweston/libweston.h>
#include "console-keys.h"
#include "display.h"

/* Exported by our pinned libweston 12. The private backend.h and
 * libweston-internal.h headers aren't installed in the development package. */
void weston_seat_init(struct weston_seat *, struct weston_compositor *, const char *);
int weston_seat_init_keyboard(struct weston_seat *, struct xkb_keymap *);
int weston_seat_init_pointer(struct weston_seat *);
void weston_seat_release(struct weston_seat *);
void notify_key(struct weston_seat *, const struct timespec *, uint32_t,
                enum wl_keyboard_key_state, enum weston_key_state_update);
void notify_motion_absolute(struct weston_seat *, const struct timespec *, struct weston_coord_global);
void notify_button(struct weston_seat *, const struct timespec *, int32_t, enum wl_pointer_button_state);
void notify_axis_source(struct weston_seat *, uint32_t);
void notify_axis(struct weston_seat *, const struct timespec *, struct weston_pointer_axis_event *);
void notify_pointer_frame(struct weston_seat *);

static struct {
    struct weston_seat seat;
    struct wl_event_source *esc_timer, *mouse_timer;
    struct dreamy_mouse mouse;
    unsigned wheel;
    bool old_mouse;
    int x, y, width, height;
    enum { NORMAL, ESCAPE, ARROW, PAGE_UP, PAGE_DOWN } state;
} input;

static void send_key(unsigned key, unsigned modifier)
{
    struct timespec t;
    weston_compositor_get_time(&t);
    if (modifier) notify_key(&input.seat,&t,modifier,WL_KEYBOARD_KEY_STATE_PRESSED,STATE_UPDATE_AUTOMATIC);
    notify_key(&input.seat,&t,key,WL_KEYBOARD_KEY_STATE_PRESSED,STATE_UPDATE_AUTOMATIC);
    notify_key(&input.seat,&t,key,WL_KEYBOARD_KEY_STATE_RELEASED,STATE_UPDATE_AUTOMATIC);
    if (modifier) notify_key(&input.seat,&t,modifier,WL_KEYBOARD_KEY_STATE_RELEASED,STATE_UPDATE_AUTOMATIC);
}

static void input_key(unsigned char ch)
{
    /* Preserve terminal shortcuts such as Ctrl-C, Ctrl-L and Ctrl-Z.
     * CR/LF, Tab and Backspace have dedicated console meanings. */
    bool control = ch >= 1 && ch <= 26 && ch != 8 && ch != 9 && ch != 10 && ch != 13;
    if (control) ch += 'a' - 1;
    if (ch == 13) ch = 10;   /* CR and LF both produce Enter */
    if (ch == 127) ch = 8;   /* Backspace */
    for (unsigned key = 1; key < sizeof(console_plain)-1; ++key) {
        bool shift = console_plain[key] != ch;
        if (shift && console_shift[key] != ch) continue;
        send_key(key,control ? 29 : shift ? 42 : 0);
        return;
    }
}

static void input_move(long dx, long dy)
{
    struct timespec t;
    long x = input.x + dx, y = input.y + dy;
    input.x = x < 0 ? 0 : x >= input.width ? input.width-1 : x;
    input.y = y < 0 ? 0 : y >= input.height ? input.height-1 : y;
    struct weston_coord_global pos = { .c = {input.x, input.y} };
    weston_compositor_get_time(&t);
    notify_motion_absolute(&input.seat,&t,pos);
    notify_pointer_frame(&input.seat);
}

static void input_button(unsigned index, enum wl_pointer_button_state state)
{
    struct timespec t;
    weston_compositor_get_time(&t);
    notify_button(&input.seat,&t,0x110+index,state); /* BTN_LEFT, RIGHT, MIDDLE */
    notify_pointer_frame(&input.seat);
}

static void input_scroll(int steps)
{
    struct timespec t;
    if (steps > 120) steps = 120;
    if (steps < -120) steps = -120;
    struct weston_pointer_axis_event event = {
        .axis = WL_POINTER_AXIS_VERTICAL_SCROLL, .value = steps*10.0,
        .has_discrete = true, .discrete = steps,
    };
    weston_compositor_get_time(&t);
    notify_axis_source(&input.seat,WL_POINTER_AXIS_SOURCE_WHEEL);
    notify_axis(&input.seat,&t,&event);
    notify_pointer_frame(&input.seat);
}

/* The kernel accumulates signed deltas, independently from the serial
 * pointer. Apply only new movement so an idle USB device never warps it. */
static void input_byte(unsigned char ch);

static int input_poll(void *data)
{
    (void)data;
    /* The km console has no EVFILT_READ. Check queued bytes first so a
     * quiet terminal never blocks the compositor or the pointer timer. */
    int available = 0;
    if (ioctl(STDIN_FILENO,FIONREAD,&available) == 0 && available > 0) {
        unsigned char buf[128];
        ssize_t n = read(STDIN_FILENO,buf,sizeof buf);
        for (ssize_t i = 0; i < n; ++i) input_byte(buf[i]);
    }
    struct dreamy_pointer pointer = {.wheel=input.wheel};
    int rc = -1;
    if (!input.old_mouse) {
        rc = ioctl(STDIN_FILENO,DREAMY_POINTER,&pointer);
        if (rc < 0 && (errno==ENOTTY || errno==EINVAL)) input.old_mouse = true;
    }
    if (input.old_mouse) rc = ioctl(STDIN_FILENO,DREAMY_MOUSE,&pointer.mouse);
    if (rc == 0) {
        struct dreamy_mouse m = pointer.mouse;
        if (m.seen && (m.x != input.mouse.x || m.y != input.mouse.y))
            input_move((long)m.x-input.mouse.x,(long)m.y-input.mouse.y);
        for (unsigned i=0; i<3; i++) {
            unsigned bit=1u<<i;
            if ((m.buttons ^ input.mouse.buttons) & bit)
                input_button(i,(m.buttons & bit) ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
        }
        /* HID counts up, Wayland counts down. Use wrapping subtraction. */
        if (pointer.wheel != input.wheel) input_scroll((int)(input.wheel-pointer.wheel));
        input.wheel = pointer.wheel;
        input.mouse = m;
    }
    wl_event_source_timer_update(input.mouse_timer,20);
    return 0;
}

/* TTY reads can split a CSI sequence anywhere. Disambiguate a lone Escape
 * without blocking the Wayland event loop while waiting for more input. */
static int input_escape(void *data)
{
    (void)data;
    if (input.state != NORMAL) input_key(27);
    input.state = NORMAL;
    return 0;
}

static void input_byte(unsigned char ch)
{
    if (input.state == ESCAPE && (ch == '[' || ch == 'O')) {
        input.state = ARROW;
        wl_event_source_timer_update(input.esc_timer,75);
        return;
    }
    if (input.state != NORMAL) {
        wl_event_source_timer_update(input.esc_timer,0);
        if (input.state == PAGE_UP || input.state == PAGE_DOWN) {
            if (ch == '~') send_key(input.state == PAGE_UP ? 104 : 109,0);
            input.state = NORMAL;
            return;
        }
        if (input.state == ARROW) {
            input.state = NORMAL;
            switch (ch) {
            case 'A': send_key(103,0); return;
            case 'B': send_key(108,0); return;
            case 'C': send_key(106,0); return;
            case 'D': send_key(105,0); return;
            case '5': case '6':
                input.state = ch == '5' ? PAGE_UP : PAGE_DOWN;
                wl_event_source_timer_update(input.esc_timer,75);
                return;
            default: return;
            }
        }
        input_escape(NULL);
    }
    if (ch == 27) {
        input.state = ESCAPE;
        wl_event_source_timer_update(input.esc_timer,75);
    } else if (ch == 0 || ch == 16) { /* Ctrl-Space or Ctrl-P */
        input_button(0,WL_POINTER_BUTTON_STATE_PRESSED);
        input_button(0,WL_POINTER_BUTTON_STATE_RELEASED);
    } else input_key(ch);
}

static void input_fini(void)
{
    if (input.esc_timer) wl_event_source_remove(input.esc_timer);
    if (input.mouse_timer) wl_event_source_remove(input.mouse_timer);
    if (input.seat.compositor) weston_seat_release(&input.seat);
    input.esc_timer = input.mouse_timer = NULL;
    input.seat.compositor = NULL;
}

static int input_init(struct weston_compositor *ec, int width, int height)
{
    struct wl_event_loop *loop = wl_display_get_event_loop(ec->wl_display);
    input.width = width; input.height = height;
    input.x = width/2; input.y = height/2;
    input.state = NORMAL;
    input.mouse = (struct dreamy_mouse){0};
    input.old_mouse = false;
    input.wheel = 0;
    /* kiosk-shell needs the seat before the first xdg surface is mapped. */
    weston_seat_init(&input.seat,ec,"dreamyOS");
    if (weston_seat_init_keyboard(&input.seat,NULL) < 0 || weston_seat_init_pointer(&input.seat) < 0)
        goto fail;
    input.esc_timer = wl_event_loop_add_timer(loop,input_escape,NULL);
    if (!input.esc_timer) goto fail;
    input.mouse_timer = wl_event_loop_add_timer(loop,input_poll,NULL);
    if (!input.mouse_timer || wl_event_source_timer_update(input.mouse_timer,20) < 0) goto fail;
    input_move(0,0);
    return 0;
fail:
    input_fini();
    return -1;
}
