// Report a single active scanout. Never guess which monitor the user selected.
#include <fcntl.h>
#include <glob.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

struct scanout {
    const char *card;
    uint32_t plane, width, height, fourcc;
    bool linear;
};

static bool primary_plane(int fd, const drmModePlane *plane, uint32_t primary_fb)
{
    bool primary = plane->fb_id == primary_fb;
    drmModeObjectProperties *props = drmModeObjectGetProperties(fd, plane->plane_id, DRM_MODE_OBJECT_PLANE);
    if (!props) return primary;
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[i]);
        if (!prop) continue;
        bool type = !strcmp(prop->name, "type");
        drmModeFreeProperty(prop);
        if (type) {
            primary = props->prop_values[i] == DRM_PLANE_TYPE_PRIMARY;
            break;
        }
    }
    drmModeFreeObjectProperties(props);
    return primary;
}

static bool find_plane(int fd, const drmModeCrtc *crtc, struct scanout *out)
{
    drmModePlaneRes *planes = drmModeGetPlaneResources(fd);
    bool found = false;
    if (!planes) return false;
    for (uint32_t i = 0; i < planes->count_planes && !found; i++) {
        drmModePlane *p = drmModeGetPlane(fd, planes->planes[i]);
        if (!p) continue;
        if (p->crtc_id == crtc->crtc_id && p->fb_id && primary_plane(fd, p, crtc->buffer_id)) {
            drmModeFB2 *fb = drmModeGetFB2(fd, p->fb_id);
            if (fb && fb->width == crtc->mode.hdisplay && fb->height == crtc->mode.vdisplay) {
                out->plane = p->plane_id;
                out->width = fb->width;
                out->height = fb->height;
                out->fourcc = fb->pixel_format;
                out->linear = !(fb->flags & DRM_MODE_FB_MODIFIERS) || fb->modifier == DRM_FORMAT_MOD_LINEAR;
                found = true;
            }
            if (fb) drmModeFreeFB2(fb);
        }
        drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(planes);
    return found;
}

int main(void)
{
    glob_t cards = {0};
    if (glob("/dev/dri/card[0-9]*", 0, NULL, &cards)) return 1;
    unsigned active = 0;
    struct scanout screen = {0};
    for (size_t i = 0; i < cards.gl_pathc; i++) {
        int fd = open(cards.gl_pathv[i], O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
        drmModeRes *resources = drmModeGetResources(fd);
        if (resources) {
            for (int n = 0; n < resources->count_crtcs; n++) {
                drmModeCrtc *crtc = drmModeGetCrtc(fd, resources->crtcs[n]);
                if (!crtc) continue;
                if (crtc->mode_valid) {
                    active++;
                    if (active == 1 && !crtc->x && !crtc->y && find_plane(fd, crtc, &screen))
                        screen.card = cards.gl_pathv[i];
                }
                drmModeFreeCrtc(crtc);
            }
            drmModeFreeResources(resources);
        }
        close(fd);
    }
    bool ok = active == 1 && screen.card != NULL;
    if (ok)
        printf("%s %u %u %u %08" PRIx32 " %u\n", screen.card, screen.plane,
               screen.width, screen.height, screen.fourcc, (unsigned)screen.linear);
    else
        fprintf(stderr, "No unique, full-size primary plane (%u active CRTCs)\n", active);
    globfree(&cards);
    return ok ? 0 : 1;
}
