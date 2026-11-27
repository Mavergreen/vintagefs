/* platform: host-agnostic -- finfo.h, on libhfs's internals (the catalog record and the volume) */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <string.h>
#include "libhfs.h"
#include "volume.h"
/* platform: libhfs.h has just included hfs.h, which has no include guard; finfo.h must not include it again */
#define VF_HFSAPI_H
#include "finfo.h"

static void put16(unsigned char *p, long v) { p[0] = (unsigned char)(v >> 8); p[1] = (unsigned char)v; }
static void put32(unsigned char *p, unsigned long v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }
static short get16(const unsigned char *p) { return (short)(p[0] << 8 | p[1]); }
static unsigned long get32(const unsigned char *p) { return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3]; }

static int fail(void) { return errno ? -errno : -EIO; }

/* spec: Inside Macintosh: Macintosh Toolbox Essentials 7-47 (FInfo, FXInfo, DInfo, DXInfo), as apple.h lays them out */
static void pack(const CatDataRec *c, unsigned char o[32]) {
  if (c->cdrType == cdrDirRec) {
    const DInfo *d = &c->u.dir.dirUsrInfo; const DXInfo *x = &c->u.dir.dirFndrInfo;
    put16(o, d->frRect.top); put16(o + 2, d->frRect.left); put16(o + 4, d->frRect.bottom); put16(o + 6, d->frRect.right);
    put16(o + 8, d->frFlags); put16(o + 10, d->frLocation.v); put16(o + 12, d->frLocation.h); put16(o + 14, d->frView);
    put16(o + 16, x->frScroll.v); put16(o + 18, x->frScroll.h); put32(o + 20, (unsigned long)x->frOpenChain);
    put16(o + 24, x->frUnused); put16(o + 26, x->frComment); put32(o + 28, (unsigned long)x->frPutAway);
  } else {
    const FInfo *f = &c->u.fil.filUsrWds; const FXInfo *x = &c->u.fil.filFndrInfo;
    put32(o, (unsigned long)f->fdType); put32(o + 4, (unsigned long)f->fdCreator); put16(o + 8, f->fdFlags);
    put16(o + 10, f->fdLocation.v); put16(o + 12, f->fdLocation.h); put16(o + 14, f->fdFldr);
    put16(o + 16, x->fdIconID);
    for (int i = 0; i < 4; i++) put16(o + 18 + 2 * i, x->fdUnused[i]);
    put16(o + 26, x->fdComment); put32(o + 28, (unsigned long)x->fdPutAway);
  }
}

static void unpack(CatDataRec *c, const unsigned char *in) {
  if (c->cdrType == cdrDirRec) {
    DInfo *d = &c->u.dir.dirUsrInfo; DXInfo *x = &c->u.dir.dirFndrInfo;
    d->frRect.top = get16(in); d->frRect.left = get16(in + 2); d->frRect.bottom = get16(in + 4); d->frRect.right = get16(in + 6);
    d->frFlags = get16(in + 8); d->frLocation.v = get16(in + 10); d->frLocation.h = get16(in + 12); d->frView = get16(in + 14);
    x->frScroll.v = get16(in + 16); x->frScroll.h = get16(in + 18); x->frOpenChain = (LongInt)get32(in + 20);
    x->frUnused = get16(in + 24); x->frComment = get16(in + 26); x->frPutAway = (LongInt)get32(in + 28);
  } else {
    FInfo *f = &c->u.fil.filUsrWds; FXInfo *x = &c->u.fil.filFndrInfo;
    f->fdType = (OSType)get32(in); f->fdCreator = (OSType)get32(in + 4); f->fdFlags = get16(in + 8);
    f->fdLocation.v = get16(in + 10); f->fdLocation.h = get16(in + 12); f->fdFldr = get16(in + 14);
    x->fdIconID = get16(in + 16);
    for (int i = 0; i < 4; i++) x->fdUnused[i] = get16(in + 18 + 2 * i);
    x->fdComment = get16(in + 26); x->fdPutAway = (LongInt)get32(in + 28);
  }
}

int vf_finfo_get(hfsvol *vol, const char *macpath, unsigned char out[32]) {
  CatDataRec c;
  errno = 0;
  if (v_resolve(&vol, macpath, &c, 0, 0, 0) <= 0) return errno ? -errno : -ENOENT;
  pack(&c, out);
  return 0;
}

int vf_finfo_set(hfsvol *vol, const char *macpath, const unsigned char in[32]) {
  CatDataRec c; node n;
  errno = 0;
  if (v_resolve(&vol, macpath, &c, 0, 0, &n) <= 0) return errno ? -errno : -ENOENT;
  if (vol->flags & HFS_VOL_READONLY) return -EROFS;
  unpack(&c, in);
  if (c.cdrType == cdrFilRec) {
    /* an open handle writes its own copy of the record back on close: give it the new Finder info too */
    for (hfsfile *f = vol->files; f; f = f->next) {
      if (f->cat.u.fil.filFlNum == c.u.fil.filFlNum) unpack(&f->cat, in);
    }
  }
  return v_putcatrec(&c, &n) == -1 ? fail() : 0;
}

int vf_mark_in_use(hfsvol *vol) {
  errno = 0;
  return v_dirty(vol) == -1 ? fail() : 0;
}
