/* Weston 12 reports frame_signal with the GL context current, immediately
 * before the headless pbuffer is swapped. Present it on the XNU GOP console. */
#define _GNU_SOURCE
#include <libweston/libweston.h>
#include <sys/ioctl.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "display.h"
#include "input.c"

/* GLES 2 and GL_MESA_pack_invert. The target is pinned to Mesa llvmpipe. */
extern void glPixelStorei(unsigned,int);
extern void glReadPixels(int,int,int,int,unsigned,unsigned,void *);
extern unsigned glGetError(void);
extern const unsigned char *glGetString(unsigned);
enum { GL_RENDERER=0x1f01, GL_BGRA_EXT=0x80e1, GL_UNSIGNED_BYTE=0x1401,
       GL_PACK_INVERT_MESA=0x8758, GL_EXTENSIONS=0x1f03 };
static struct dreamy_frame frame;
static struct wl_listener repaint, destroy;
static int started, invert;
static struct weston_compositor *compositor;
static struct weston_output *output;
static bool full_only, reported_partial;
/* read_pixels is the first member of weston_renderer in pinned Weston 12.0.4.
 * Its private header is not installed by libweston. */
static int (*pixman_read)(struct weston_output *,const struct pixel_format_info *,
                          void *,uint32_t,uint32_t,uint32_t,uint32_t);

/* Weston and the GOP count from the top, GLES from the bottom. Each
 * rectangle is packed tightly, with a spare scratch row for manual flips. */
static unsigned read_back(unsigned x, unsigned y, unsigned width, unsigned height)
{
    unsigned char *out=(void *)frame.pixels;
    if (pixman_read)
        return pixman_read(output,compositor->read_format,out,x,y,width,height)<0;
    if (invert) glPixelStorei(GL_PACK_INVERT_MESA,1);
    glReadPixels(x,frame.height-y-height,width,height,GL_BGRA_EXT,GL_UNSIGNED_BYTE,out);
    if (invert) glPixelStorei(GL_PACK_INVERT_MESA,0);
    unsigned err=glGetError();
    if (!err && !invert) {
        unsigned row=width*4;
        for (unsigned j=0;j<height/2;j++) {
            unsigned char *top=out+j*row, *bottom=out+(height-1-j)*row;
            memcpy(out+height*row,top,row);
            memcpy(top,bottom,row);
            memcpy(bottom,out+height*row,row);
        }
    }
    return err;
}

static bool present_damage(pixman_region32_t *damage)
{
    if (!damage || full_only || output->x || output->y || output->current_scale!=1 ||
        output->transform!=WL_OUTPUT_TRANSFORM_NORMAL) return false;

    int count;
    pixman_box32_t *boxes=pixman_region32_rectangles(damage,&count);
    /* Avoid expensive GL synchronization for fragmented or near-full frames. */
    if (count>24) return false;
    unsigned area=0;
    for (int i=0;i<count;i++) {
        pixman_box32_t b=boxes[i];
        if (b.x1<0 || b.y1<0 || b.x2<=b.x1 || b.y2<=b.y1 ||
            b.x2>(int)frame.width || b.y2>(int)frame.height) return false;
        area+=(b.x2-b.x1)*(b.y2-b.y1);
    }
    if (area>frame.width*frame.height*2/3) return false;
    for (int i=0;i<count;i++) {
        pixman_box32_t b=boxes[i];
        struct dreamy_rect r={{frame.pixels,b.x2-b.x1,b.y2-b.y1},b.x1,b.y1};
        if (read_back(r.x,r.y,r.frame.width,r.frame.height) || ioctl(0,DREAMY_RECT,&r)<0) {
            /* Kernels without DREAMY_RECT still support full-frame blits. */
            full_only=true;
            return false;
        }
    }
    if (count && !reported_partial) {
        weston_log("dreamyOS: rectangular framebuffer updates enabled\n");
        reported_partial=true;
    }
    return true;
}

static void present(struct wl_listener *listener, void *damage)
{
    if (!started && !pixman_read) {
        const char *renderer=(void *)glGetString(GL_RENDERER);
        if (!renderer || !strstr(renderer,"llvmpipe")) {
            weston_log("dreamyOS: llvmpipe is required, got %s\n",renderer ? renderer : "no GL context");
            weston_compositor_exit_with_code(compositor,1);
            return;
        }
        const char *extensions=(void *)glGetString(GL_EXTENSIONS);
        invert=extensions && strstr(extensions,"GL_MESA_pack_invert");
    }
    if (started && present_damage(damage)) return;
    unsigned err=read_back(0,0,frame.width,frame.height);
    if (err) {
        weston_log("dreamyOS: framebuffer readback failed (%#x)\n",err);
        weston_compositor_exit_with_code(compositor,1);
        return;
    }
    if (ioctl(0,DREAMY_BLIT,&frame)<0) {
        perror("dreamyOS: framebuffer blit");
        weston_compositor_exit_with_code(compositor,1);
        return;
    }
    if (!started) {
        weston_log("dreamyOS: Weston presenting %ux%u via %s on XNU\n",
                   frame.width,frame.height,pixman_read ? "pixman" : "llvmpipe");
        const char *notify=getenv("DREAMY_READY_FD");
        if (notify) {
            int fd=atoi(notify);
            if (fd>3) {
                ssize_t n;
                do { n=write(fd,"R",1); } while (n<0 && errno==EINTR);
                close(fd);
                if (n!=1) {
                    weston_log("dreamyOS: cannot notify init of first frame\n");
                    weston_compositor_exit_with_code(compositor,1);
                    return;
                }
            }
        }
    }
    started=1;
}
static void stop(struct wl_listener *listener, void *data)
{
    wl_list_remove(&repaint.link);
    wl_list_remove(&destroy.link);
    input_fini();
    free((void *)frame.pixels);
    ioctl(0,DREAMY_TEXT,NULL);
}
WL_EXPORT int wet_module_init(struct weston_compositor *ec,int *argc,char *argv[])
{
    struct dreamy_screen screen;
    if (wl_list_empty(&ec->output_list) || ioctl(0,DREAMY_SCREEN,&screen)<0) return -1;
    output=wl_container_of(ec->output_list.next,output,link);
    if (output->width!=(int)screen.width || output->height!=(int)screen.height ||
        screen.width>8192 || screen.height>8192) return -1;
    compositor=ec;
    if (getenv("DREAMY_PIXMAN")) {
        if (!ec->renderer) return -1;
        memcpy(&pixman_read,ec->renderer,sizeof pixman_read);
        if (!pixman_read) return -1;
    }
    frame.width=screen.width;
    frame.height=screen.height;
    frame.pixels=(unsigned long)calloc(frame.height+1,frame.width*4);
    if (!frame.pixels) return -1;
    if (input_init(ec,frame.width,frame.height)<0) { free((void *)frame.pixels); return -1; }
    repaint.notify=present;
    wl_signal_add(&output->frame_signal,&repaint);
    weston_compositor_add_destroy_listener_once(ec,&destroy,stop);
    return 0;
}
