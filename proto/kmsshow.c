// kmsshow: show a raw 720x480-ish RGB image on an HDMI connector via KMS, with an explicit
// picture-aspect variant of the mode (needs DRM_CLIENT_CAP_ASPECT_RATIO, which modetest/sway don't set).
//
//   kmsshow <card> <connector-name> <WxH> <aspect: none|4:3|16:9> <image.rgb> [seconds]
//   e.g. doas ./kmsshow /dev/dri/card0 HDMI-A-2 720x480 16:9 pattern.rgb 30
//
// image.rgb = raw RGB24, exactly W*H*3 bytes. Lists all modes (with aspect) on stderr.
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static const char *ar_name(uint32_t flags) {
    switch(flags & DRM_MODE_FLAG_PIC_AR_MASK) {
    case DRM_MODE_FLAG_PIC_AR_4_3: return "4:3";
    case DRM_MODE_FLAG_PIC_AR_16_9: return "16:9";
    case DRM_MODE_FLAG_PIC_AR_64_27: return "64:27";
    case DRM_MODE_FLAG_PIC_AR_256_135: return "256:135";
    default: return "none";
    }
}

int main(int argc, char **argv) {
    if(argc < 6) {
        fprintf(stderr, "usage: %s card connector WxH aspect image.rgb [seconds]\n", argv[0]);
        return 1;
    }
    int w, h;
    sscanf(argv[3], "%dx%d", &w, &h);
    const char *want_ar = argv[4];
    int secs = argc > 6 ? atoi(argv[6]) : 30;

    int fd = open(argv[1], O_RDWR | O_CLOEXEC);
    if(fd < 0) { perror("open card"); return 1; }
    if(drmSetClientCap(fd, DRM_CLIENT_CAP_ASPECT_RATIO, 1)) perror("cap aspect");
    drmModeRes *res = drmModeGetResources(fd);
    drmModeConnector *conn = NULL;
    for(int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *c = drmModeGetConnector(fd, res->connectors[i]);
        char name[32];
        snprintf(name, sizeof(name), "%s-%u", drmModeGetConnectorTypeName(c->connector_type), c->connector_type_id);
        if(strcmp(name, argv[2]) == 0 && c->connection == DRM_MODE_CONNECTED) { conn = c; break; }
        drmModeFreeConnector(c);
    }
    if(!conn) { fprintf(stderr, "connector %s not connected\n", argv[2]); return 1; }

    drmModeModeInfo *mode = NULL;
    for(int i = 0; i < conn->count_modes; i++) {
        drmModeModeInfo *m = &conn->modes[i];
        fprintf(stderr, "  mode %d: %ux%u@%u aspect=%s flags=0x%x clock=%u\n", i, m->hdisplay, m->vdisplay,
                m->vrefresh, ar_name(m->flags), m->flags, m->clock);
        if(!mode && m->hdisplay == w && m->vdisplay == h && strcmp(ar_name(m->flags), want_ar) == 0) mode = m;
    }
    if(!mode) { fprintf(stderr, "no %dx%d mode with aspect %s\n", w, h, want_ar); return 1; }
    fprintf(stderr, "using %s %s (clock %u)\n", mode->name, ar_name(mode->flags), mode->clock);

    // pick a CRTC usable by the connector's encoder
    uint32_t crtc_id = 0;
    for(int e = 0; e < conn->count_encoders && !crtc_id; e++) {
        drmModeEncoder *enc = drmModeGetEncoder(fd, conn->encoders[e]);
        for(int i = 0; i < res->count_crtcs; i++)
            if(enc->possible_crtcs & (1u << i)) { crtc_id = res->crtcs[i]; break; }
        drmModeFreeEncoder(enc);
    }

    struct drm_mode_create_dumb cd = {.width = w, .height = h, .bpp = 32};
    if(drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) { perror("create dumb"); return 1; }
    uint32_t fb;
    if(drmModeAddFB(fd, w, h, 24, 32, cd.pitch, cd.handle, &fb)) { perror("addfb"); return 1; }
    struct drm_mode_map_dumb md = {.handle = cd.handle};
    drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md);
    uint8_t *px = mmap(0, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);

    FILE *f = fopen(argv[5], "rb");
    if(!f) { perror("image"); return 1; }
    uint8_t *rgb = malloc((size_t)w * h * 3);
    if(fread(rgb, 1, (size_t)w * h * 3, f) != (size_t)w * h * 3) { fprintf(stderr, "short image\n"); return 1; }
    for(int y = 0; y < h; y++)
        for(int x = 0; x < w; x++) {
            uint8_t *s = rgb + (y * w + x) * 3;
            uint32_t *d = (uint32_t *)(px + y * cd.pitch) + x;
            *d = (s[0] << 16) | (s[1] << 8) | s[2];  // XRGB8888
        }

    if(drmModeSetCrtc(fd, crtc_id, fb, 0, 0, &conn->connector_id, 1, mode)) { perror("setcrtc"); return 1; }
    fprintf(stderr, "showing for %d s\n", secs);
    sleep(secs);
    return 0;
}
