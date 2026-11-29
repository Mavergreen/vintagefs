/* platform: host-agnostic -- verify.h, read from the volume's own bytes (the classic HFS layout, Inside Macintosh: Files,
 *           chapter 2): it shares only libhfs's key unpacking and its MacRoman sort order, so it checks what libhfs
 *           writes rather than trusting it. Reads are whole 512-byte sectors at sector offsets, as a raw device needs. */
/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/* platform: libhfs.h includes hfs.h, which has no include guard */
#define VF_HFSAPI_H
#include "libhfs.h"
#include "data.h"
#include "record.h"
#include "verify.h"

#define SECTOR 512
#define MDB_AT 1024
#define NODE 512
#define MAX_DEPTH 8
#define CNID_ROOT_PARENT 1
#define CNID_ROOT 2
#define CNID_EXTENTS 3
#define CNID_CATALOG 4
#define FORK_DATA 0x00
#define FORK_RSRC 0xFF

struct ext { unsigned start, count; };
struct ovf { unsigned fnum, fork, fabn; struct ext e[3]; };
struct crec {
  int type;
  unsigned par, id, val, tpar, children;
  char name[32], tname[32];
  unsigned long lg[2], py[2];
  struct ext first[2][3];
};
struct tree {
  const char *name;
  unsigned fnum;
  struct ext *ext; size_t next;
  unsigned long flsize;
  unsigned depth, root, nrecs, fnode, lnode, nnodes, free;
  unsigned char *seen;
  unsigned *leaves; size_t nleaves;
  unsigned char last[NODE]; int have_last;
  unsigned long counted;
};
struct v {
  int fd, problems;
  void (*say)(void *, const char *); void *ctx;
  unsigned alblksz, nmalblks, alblst, vbmst, freebks, nxtcnid, nmfls, nmrtdirs, filcnt, dircnt;
  unsigned char *owner;
  struct ovf *ovf; size_t novf;
  struct crec *cat; size_t ncat;
};

static unsigned be16(const unsigned char *p) { return (unsigned)p[0] << 8 | p[1]; }
static unsigned be32(const unsigned char *p) { return (unsigned)p[0] << 24 | (unsigned)p[1] << 16 | (unsigned)p[2] << 8 | p[3]; }

static void problem(struct v *v, const char *fmt, ...) {
  char b[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof b, fmt, ap);
  va_end(ap);
  v->problems++;
  if (v->say) v->say(v->ctx, b);
}

static int rd(struct v *v, unsigned long long at, unsigned char *buf, size_t n) {
  ssize_t k = pread(v->fd, buf, n, (off_t)at);
  if (k == (ssize_t)n) return 0;
  return k < 0 ? -errno : -EIO;
}

/* ---- extents and the allocation map ---- */

static int push(struct ext **list, size_t *n, struct ext e) {
  struct ext *l = realloc(*list, (*n + 1) * sizeof *l);
  if (!l) return -1;
  *list = l; l[(*n)++] = e;
  return 0;
}

/* FIRST (an extent record in the catalog or MDB), then the extents tree's records for FNUM's FORK in order, marked as
 * owned, and returned in *OUT when OUT is given: the number of allocation blocks */
static unsigned long fork_extents(struct v *v, const char *what, unsigned fnum, unsigned fork, const struct ext first[3],
                                  struct ext **out, size_t *nout) {
  size_t n = 0; struct ext *list = NULL; unsigned long blocks = 0;
  for (int i = 0; i < 3 && first[i].count; i++) { if (push(&list, &n, first[i])) break; blocks += first[i].count; }
  for (int more = 1; more;) {
    more = 0;
    for (size_t i = 0; i < v->novf; i++) {
      const struct ovf *o = &v->ovf[i];
      if (o->fnum != fnum || o->fork != fork || o->fabn != blocks || !o->e[0].count) continue;
      for (int j = 0; j < 3 && o->e[j].count; j++) { if (push(&list, &n, o->e[j])) break; blocks += o->e[j].count; }
      more = 1;
      break;
    }
  }
  for (size_t i = 0; i < v->novf; i++)
    if (v->ovf[i].fnum == fnum && v->ovf[i].fork == fork && v->ovf[i].fabn > blocks)
      problem(v, "%s has extent records that do not follow on (one starts at file block %u, after %lu)", what, v->ovf[i].fabn, blocks);
  for (size_t i = 0; i < n; i++) {
    if ((unsigned long)list[i].start + list[i].count > v->nmalblks) {
      problem(v, "%s has an extent outside the volume (blocks %u to %u of %u)", what, list[i].start,
              list[i].start + list[i].count - 1, v->nmalblks);
      continue;
    }
    int shared = 0;
    for (unsigned b = list[i].start; b < list[i].start + list[i].count; b++) { if (v->owner[b]) shared = 1; v->owner[b] = 1; }
    if (shared) problem(v, "%s uses allocation blocks %u to %u, some of which belong to more than one file", what,
                        list[i].start, list[i].start + list[i].count - 1);
  }
  if (out) { *out = list; *nout = n; } else free(list);
  return blocks;
}

static void bitmap(struct v *v) {
  unsigned sectors = (v->nmalblks + SECTOR * 8 - 1) / (SECTOR * 8);
  unsigned char s[SECTOR];
  unsigned long missing = 0, leaked = 0, freebits = 0; unsigned first_missing = 0, first_leaked = 0;
  for (unsigned i = 0; i < sectors; i++) {
    if (rd(v, (unsigned long long)(v->vbmst + i) * SECTOR, s, SECTOR) < 0) { problem(v, "The volume bitmap cannot be read"); return; }
    for (unsigned j = 0; j < SECTOR * 8; j++) {
      unsigned b = i * SECTOR * 8 + j;
      if (b >= v->nmalblks) break;
      int set = s[j / 8] >> (7 - j % 8) & 1;
      if (!set) freebits++;
      if (v->owner[b] && !set && !missing++) first_missing = b;
      if (!v->owner[b] && set && !leaked++) first_leaked = b;
    }
  }
  if (missing) problem(v, "%lu allocation blocks are in use but free in the bitmap (the first is %u)", missing, first_missing);
  if (leaked) problem(v, "%lu allocation blocks are marked in the bitmap but unused (the first is %u)", leaked, first_leaked);
  if (freebits != v->freebks) problem(v, "The MDB's free block count is %u, but the bitmap has %lu free", v->freebks, freebits);
}

/* ---- B-trees ---- */

/* node N of T into BUF, its descriptor and record offsets checked: the number of records, or -1 */
static int read_node(struct v *v, struct tree *t, unsigned n, unsigned char *buf) {
  if (n >= t->nnodes) { problem(v, "The %s B*-tree points to node %u, past its last (%u)", t->name, n, t->nnodes); return -1; }
  unsigned long long byte = (unsigned long long)n * NODE, fabn = byte / v->alblksz, within = byte % v->alblksz;
  for (size_t i = 0; i < t->next; i++) {
    if (fabn < t->ext[i].count) {
      unsigned long long at = (unsigned long long)v->alblst * SECTOR + (t->ext[i].start + fabn) * v->alblksz + within;
      if (rd(v, at, buf, NODE) < 0) { problem(v, "The %s B*-tree's node %u cannot be read", t->name, n); return -1; }
      unsigned nrecs = be16(buf + 10);
      if (nrecs > (NODE - 14) / 2) { problem(v, "The %s B*-tree's node %u claims %u records", t->name, n, nrecs); return -1; }
      unsigned prev = 14;
      for (unsigned r = 0; r <= nrecs; r++) {
        unsigned o = be16(buf + NODE - 2 * (r + 1));
        if (o < prev || o > NODE - 2 * (nrecs + 1) || (o & 1) || (r == 0 && o != 14)) {
          problem(v, "The %s B*-tree's node %u has a bad record offset", t->name, n); return -1;
        }
        prev = o;
      }
      return (int)nrecs;
    }
    fabn -= t->ext[i].count;
  }
  problem(v, "The %s B*-tree's node %u lies past the end of its file", t->name, n);
  return -1;
}

/* record R of the node in BUF (its offsets already checked), and its length */
static const unsigned char *rec(const unsigned char *buf, unsigned r, unsigned *len) {
  unsigned o = be16(buf + NODE - 2 * (r + 1)), e = be16(buf + NODE - 2 * (r + 2));
  *len = e - o;
  return buf + o;
}

/* the key at K, in a record of LEN bytes, is well formed for T */
static int key_ok(const struct tree *t, const unsigned char *k, unsigned len) {
  unsigned kl = k[0];
  if (len < 1 || 1u + kl > len) return 0;
  if (t->fnum == CNID_EXTENTS) return kl == 7;
  return kl >= 6 && kl <= 37 && k[6] <= 31 && 6u + k[6] <= kl;
}

static int cmp(const struct tree *t, const unsigned char *a, const unsigned char *b) {
  if (t->fnum == CNID_EXTENTS) {
    ExtKeyRec x, y;
    r_unpackextkey(a, &x); r_unpackextkey(b, &y);
    return r_compareextkeys(&x, &y);
  }
  CatKeyRec x, y;
  r_unpackcatkey(a, &x); r_unpackcatkey(b, &y);
  if (x.ckrParID != y.ckrParID) return x.ckrParID < y.ckrParID ? -1 : 1;
  return d_relstring(x.ckrCName, y.ckrCName);
}

static void leaf_record(struct v *v, struct tree *t, unsigned n, const unsigned char *k, unsigned len);

static void walk(struct v *v, struct tree *t, unsigned n, unsigned height, const unsigned char *above) {
  unsigned char buf[NODE];
  if (n < t->nnodes && t->seen[n]) { problem(v, "The %s B*-tree reaches node %u twice", t->name, n); return; }
  int nrecs = read_node(v, t, n, buf);
  if (nrecs < 0) return;
  t->seen[n] = 1;
  int kind = (signed char)buf[8];
  if (buf[9] != height || (height == 1 ? kind != -1 : kind != 0)) {
    problem(v, "The %s B*-tree's node %u is not the %s its parent expects at height %u", t->name, n,
            height == 1 ? "leaf" : "index node", height);
    return;
  }
  if (nrecs == 0) { problem(v, "The %s B*-tree's node %u is empty", t->name, n); return; }
  if (height == 1) {
    unsigned *l = realloc(t->leaves, (t->nleaves + 1) * sizeof *l);
    if (!l) return;
    t->leaves = l; l[t->nleaves++] = n;
  }
  for (int r = 0; r < nrecs; r++) {
    unsigned len; const unsigned char *k = rec(buf, (unsigned)r, &len);
    if (!key_ok(t, k, len)) { problem(v, "The %s B*-tree's node %u has a malformed key in record %d", t->name, n, r); continue; }
    if (r == 0 && above && cmp(t, k, above) < 0) problem(v, "The %s B*-tree's node %u starts before its index key", t->name, n);
    if (height == 1) {
      if (t->have_last && cmp(t, t->last, k) >= 0)
        problem(v, "The %s B*-tree's records are out of order (node %u, record %d)", t->name, n, r);
      memcpy(t->last, k, len); t->have_last = 1;
      t->counted++;
      leaf_record(v, t, n, k, len);
    } else {
      unsigned skip = (1 + k[0] + 1) & ~1u;
      if (skip + 4 > len) { problem(v, "The %s B*-tree's node %u has a short index record", t->name, n); continue; }
      walk(v, t, be32(k + skip), height - 1, k);
    }
  }
}

/* the leaves, in the order the walk met them, against the chain from bthFNode */
static void leaf_chain(struct v *v, struct tree *t) {
  unsigned char buf[NODE];
  unsigned n = t->fnode, prev = 0; size_t i = 0;
  while (n) {
    if (i == t->nleaves || t->leaves[i] != n) { problem(v, "The %s B*-tree's leaf chain does not follow its leaves in order", t->name); return; }
    if (read_node(v, t, n, buf) < 0) return;
    if (be32(buf + 4) != prev) problem(v, "The %s B*-tree's leaf %u points back to %u, not %u", t->name, n, be32(buf + 4), prev);
    prev = n; n = be32(buf); i++;
  }
  if (i != t->nleaves) problem(v, "The %s B*-tree's leaf chain ends after %zu of %zu leaves", t->name, i, t->nleaves);
  if (prev != t->lnode) problem(v, "The %s B*-tree's last leaf is %u, but its header says %u", t->name, prev, t->lnode);
}

/* the node map (the header node's third record, then map nodes) against the nodes the walk reached */
static void node_map(struct v *v, struct tree *t, const unsigned char *hdr) {
  unsigned char buf[NODE];
  unsigned len; const unsigned char *map = rec(hdr, 2, &len);
  unsigned long used = 0, base = 0; unsigned next = be32(hdr);
  unsigned char *mapnode = calloc(t->nnodes, 1);
  if (!mapnode) return;
  for (unsigned m = next; m && m < t->nnodes && !mapnode[m];) {
    mapnode[m] = 1;
    if (read_node(v, t, m, buf) < 0) break;
    m = be32(buf);
  }
  for (;;) {
    for (unsigned long b = 0; b < (unsigned long)len * 8 && base + b < t->nnodes; b++) {
      unsigned long nn = base + b;
      int set = map[b / 8] >> (7 - b % 8) & 1;
      used += set;
      int live = t->seen[nn] || mapnode[nn];
      if (live && !set) problem(v, "The %s B*-tree's node %lu is in use but free in its map", t->name, nn);
      if (!live && set) problem(v, "The %s B*-tree's node %lu is marked in use but unreachable", t->name, nn);
    }
    base += (unsigned long)len * 8;
    if (!next || base >= t->nnodes || next >= t->nnodes || read_node(v, t, next, buf) < 0) break;
    if ((signed char)buf[8] != 2 || be16(buf + 10) < 1) { problem(v, "The %s B*-tree's map node %u is not a map node", t->name, next); break; }
    map = rec(buf, 0, &len); next = be32(buf);
  }
  free(mapnode);
  if (used != (unsigned long)t->nnodes - t->free)
    problem(v, "The %s B*-tree's header says %u of %u nodes are free, but its map marks %lu in use", t->name, t->free, t->nnodes, used);
}

static void check_tree(struct v *v, struct tree *t) {
  unsigned char hdr[NODE];
  unsigned long blocks = 0;
  for (size_t i = 0; i < t->next; i++) blocks += t->ext[i].count;
  if (blocks * v->alblksz != t->flsize)
    problem(v, "The %s file is %lu bytes long, but its extents hold %lu", t->name, t->flsize, blocks * v->alblksz);
  t->nnodes = (unsigned)((blocks * v->alblksz) / NODE);
  if (t->nnodes == 0) { problem(v, "The %s B*-tree has no nodes", t->name); return; }
  int nrecs = read_node(v, t, 0, hdr);
  if (nrecs < 3 || (signed char)hdr[8] != 1) { problem(v, "The %s B*-tree's header node is damaged", t->name); return; }
  const unsigned char *h = hdr + 14;
  t->depth = be16(h); t->root = be32(h + 2); t->nrecs = be32(h + 6); t->fnode = be32(h + 10); t->lnode = be32(h + 14);
  unsigned nodesize = be16(h + 18), nnodes = be32(h + 22); t->free = be32(h + 26);
  if (nodesize != NODE) { problem(v, "The %s B*-tree's node size is %u, not %u", t->name, nodesize, NODE); return; }
  if (nnodes > t->nnodes) { problem(v, "The %s B*-tree has %u nodes, more than its file holds (%u)", t->name, nnodes, t->nnodes); return; }
  t->nnodes = nnodes;
  if (t->nnodes == 0 || t->free > t->nnodes) { problem(v, "The %s B*-tree has %u free nodes of %u", t->name, t->free, t->nnodes); return; }
  t->seen = calloc(t->nnodes, 1);
  if (!t->seen) return;
  t->seen[0] = 1;
  if (t->depth > MAX_DEPTH) { problem(v, "The %s B*-tree is %u levels deep", t->name, t->depth); return; }
  if (t->depth == 0) {
    if (t->root || t->nrecs || t->fnode || t->lnode) problem(v, "The %s B*-tree is empty but its header points into it", t->name);
  } else if (!t->root) problem(v, "The %s B*-tree has %u levels but no root", t->name, t->depth);
  else {
    walk(v, t, t->root, t->depth, NULL);
    if (t->counted != t->nrecs) problem(v, "The %s B*-tree's header record count is %u, but its leaves hold %lu", t->name, t->nrecs, t->counted);
    leaf_chain(v, t);
  }
  node_map(v, t, hdr);
}

/* ---- leaf records ---- */

static void leaf_record(struct v *v, struct tree *t, unsigned n, const unsigned char *k, unsigned len) {
  unsigned skip = (1 + k[0] + 1) & ~1u;
  const unsigned char *d = k + skip;
  unsigned dlen = len > skip ? len - skip : 0;
  if (t->fnum == CNID_EXTENTS) {
    if (dlen < 12) { problem(v, "An extents record in node %u is short", n); return; }
    struct ovf *o = realloc(v->ovf, (v->novf + 1) * sizeof *o);
    if (!o) return;
    v->ovf = o; struct ovf *x = &o[v->novf++];
    x->fork = k[1]; x->fnum = be32(k + 2); x->fabn = be16(k + 6);
    for (int i = 0; i < 3; i++) { x->e[i].start = be16(d + 4 * i); x->e[i].count = be16(d + 4 * i + 2); }
    return;
  }
  /* platform: a folder record is 70 bytes, a file record 102, a thread 46 */
  static const unsigned need[] = { 0, 70, 102, 46, 46 };
  int type = dlen ? d[0] : 0;
  if (type < 1 || type > 4) { problem(v, "A catalog record in node %u has unknown type %d", n, type); return; }
  if (dlen < need[type]) { problem(v, "A catalog record in node %u is too short for its type", n); return; }
  struct crec *c = realloc(v->cat, (v->ncat + 1) * sizeof *c);
  if (!c) return;
  v->cat = c; c = &c[v->ncat++];
  memset(c, 0, sizeof *c);
  CatKeyRec key; r_unpackcatkey(k, &key);
  c->type = type; c->par = (unsigned)key.ckrParID; snprintf(c->name, sizeof c->name, "%s", key.ckrCName);
  if (type == 1) { c->val = be16(d + 4); c->id = be32(d + 6); }
  else if (type == 2) {
    c->id = be32(d + 20);
    /* platform: filStBlk and filRStBlk are reserved in practice: classic Mac OS writes 0, and Disk First Aid and
     *           10.9's fsck_hfs both refuse anything else */
    if (be16(d + 24) || be16(d + 34))
      problem(v, "Reserved fields in the catalog record of file %u have incorrect data (first blocks %u and %u)", c->id,
              be16(d + 24), be16(d + 34));
    c->lg[0] = be32(d + 26); c->py[0] = be32(d + 30); c->lg[1] = be32(d + 36); c->py[1] = be32(d + 40);
    for (int f = 0; f < 2; f++)
      for (int i = 0; i < 3; i++) { c->first[f][i].start = be16(d + 74 + 12 * f + 4 * i); c->first[f][i].count = be16(d + 76 + 12 * f + 4 * i); }
  } else {
    c->tpar = be32(d + 10);
    unsigned nl = d[14] > 31 ? 31 : d[14];
    memcpy(c->tname, d + 15, nl); c->tname[nl] = 0;
  }
}

static int by_id(const void *a, const void *b) {
  const struct crec *x = *(const struct crec * const *)a, *y = *(const struct crec * const *)b;
  return x->id < y->id ? -1 : x->id > y->id;
}

static struct crec *find(struct crec **idx, size_t n, unsigned id) {
  size_t lo = 0, hi = n;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (idx[mid]->id == id) return idx[mid];
    if (idx[mid]->id < id) lo = mid + 1; else hi = mid;
  }
  return NULL;
}

static void catalog(struct v *v) {
  size_t nnodes = 0;
  for (size_t i = 0; i < v->ncat; i++) if (v->cat[i].type <= 2) nnodes++;
  struct crec **idx = malloc((nnodes ? nnodes : 1) * sizeof *idx);
  if (!idx) return;
  size_t k = 0;
  for (size_t i = 0; i < v->ncat; i++) if (v->cat[i].type <= 2) idx[k++] = &v->cat[i];
  qsort(idx, nnodes, sizeof *idx, by_id);
  for (size_t i = 1; i < nnodes; i++)
    if (idx[i]->id == idx[i - 1]->id) problem(v, "Catalog ID %u is used twice", idx[i]->id);
  unsigned files = 0, dirs = 0, rootfiles = 0, rootdirs = 0;
  struct crec *root = find(idx, nnodes, CNID_ROOT);
  if (!root || root->type != 1 || root->par != CNID_ROOT_PARENT) problem(v, "The root folder is missing");
  for (size_t i = 0; i < nnodes; i++) {
    struct crec *c = idx[i];
    const char *kind = c->type == 1 ? "folder" : "file";
    if (c->type == 1) dirs++; else files++;
    if (c->par == CNID_ROOT) { if (c->type == 1) rootdirs++; else rootfiles++; }
    if (c->id >= v->nxtcnid) problem(v, "The %s \"%s\" has ID %u, not below the next ID (%u)", kind, c->name, c->id, v->nxtcnid);
    if (c->type == 1 && c->id == CNID_ROOT) continue;
    struct crec *p = find(idx, nnodes, c->par);
    if (!p || p->type != 1) problem(v, "The %s \"%s\" (ID %u) has a parent (%u) that is not a folder", kind, c->name, c->id, c->par);
    else p->children++;
  }
  for (size_t i = 0; i < nnodes; i++) {
    struct crec *c = idx[i];
    if (c->type == 1) {
      if (c->children != c->val) problem(v, "The folder \"%s\" (ID %u) holds %u items, but its valence is %u", c->name, c->id, c->children, c->val);
      struct crec *thd = NULL;
      for (size_t j = 0; j < v->ncat; j++) if (v->cat[j].type == 3 && v->cat[j].par == c->id) { thd = &v->cat[j]; break; }
      if (!thd) problem(v, "The folder \"%s\" (ID %u) has no thread record", c->name, c->id);
      else if (thd->tpar != c->par || strcmp(thd->tname, c->name) != 0)
        problem(v, "The folder \"%s\" (ID %u) has a thread record naming \"%s\" in %u", c->name, c->id, thd->tname, thd->tpar);
    } else {
      static const char *forks[] = { "data", "resource" };
      for (int f = 0; f < 2; f++) {
        char what[96]; snprintf(what, sizeof what, "The file \"%s\" (ID %u)'s %s fork", c->name, c->id, forks[f]);
        unsigned long blocks = fork_extents(v, what, c->id, f ? FORK_RSRC : FORK_DATA, c->first[f], NULL, NULL);
        if (blocks * v->alblksz != c->py[f])
          problem(v, "%s has a physical length of %lu, but its extents hold %lu", what, c->py[f], blocks * v->alblksz);
        if (c->lg[f] > c->py[f]) problem(v, "%s has a logical length of %lu, past its physical length %lu", what, c->lg[f], c->py[f]);
      }
    }
  }
  for (size_t j = 0; j < v->ncat; j++) {
    struct crec *t = &v->cat[j];
    if (t->type < 3) continue;
    struct crec *c = find(idx, nnodes, t->par);
    if (!c || c->type != (t->type == 3 ? 1 : 2))
      problem(v, "A %s thread record points to ID %u, which is no %s", t->type == 3 ? "folder" : "file", t->par, t->type == 3 ? "folder" : "file");
    else if (t->type == 4 && (t->tpar != c->par || strcmp(t->tname, c->name) != 0))
      problem(v, "The file \"%s\" (ID %u) has a thread record naming \"%s\" in %u", c->name, c->id, t->tname, t->tpar);
  }
  if (files != v->filcnt) problem(v, "The MDB's file count is %u, but the catalog holds %u files", v->filcnt, files);
  if (dirs != v->dircnt + 1) problem(v, "The MDB's folder count is %u, but the catalog holds %u folders besides the root", v->dircnt, dirs ? dirs - 1 : 0);
  if (rootfiles != v->nmfls) problem(v, "The MDB says %u files in the root folder, but it holds %u", v->nmfls, rootfiles);
  if (rootdirs != v->nmrtdirs) problem(v, "The MDB says %u folders in the root folder, but it holds %u", v->nmrtdirs, rootdirs);
  free(idx);
}

int vf_verify(int fd, void (*say)(void *ctx, const char *problem), void *ctx) {
  struct v v = { .fd = fd, .say = say, .ctx = ctx };
  unsigned char m[SECTOR];
  int r = rd(&v, MDB_AT, m, SECTOR);
  if (r < 0) return r;
  if (be16(m) != HFS_SIGWORD) { problem(&v, "There is no classic HFS volume here (no MDB signature)"); return v.problems; }
  /* platform: the MDB's fields, at their offsets in Inside Macintosh: Files */
  v.nmfls = be16(m + 12); v.vbmst = be16(m + 14); v.nmalblks = be16(m + 18); v.alblksz = be32(m + 20); v.alblst = be16(m + 28);
  v.nxtcnid = be32(m + 30); v.freebks = be16(m + 34); v.nmrtdirs = be16(m + 82); v.filcnt = be32(m + 84); v.dircnt = be32(m + 88);
  if (v.alblksz == 0 || v.alblksz % SECTOR) { problem(&v, "The allocation block size (%u) is unusable", v.alblksz); return v.problems; }
  unsigned vbmsectors = (v.nmalblks + SECTOR * 8 - 1) / (SECTOR * 8);
  if (v.vbmst < 3 || v.alblst < v.vbmst + vbmsectors) {
    problem(&v, "The volume bitmap (from sector %u) overlaps the MDB or the allocation blocks (from sector %u)", v.vbmst, v.alblst);
    return v.problems;
  }
  if (v.freebks > v.nmalblks) problem(&v, "The MDB's free block count (%u) is more than the volume's blocks (%u)", v.freebks, v.nmalblks);
  v.owner = calloc(v.nmalblks ? v.nmalblks : 1, 1);
  if (!v.owner) return -ENOMEM;

  struct ext xfirst[3], cfirst[3];
  for (int i = 0; i < 3; i++) {
    xfirst[i].start = be16(m + 134 + 4 * i); xfirst[i].count = be16(m + 136 + 4 * i);
    cfirst[i].start = be16(m + 150 + 4 * i); cfirst[i].count = be16(m + 152 + 4 * i);
  }
  struct tree xt = { .name = "extents overflow", .fnum = CNID_EXTENTS, .flsize = be32(m + 130) };
  struct tree ct = { .name = "catalog", .fnum = CNID_CATALOG, .flsize = be32(m + 146) };
  /* platform: the extents file's own extents are all in the MDB, so its tree is read before any overflow is known */
  fork_extents(&v, "The extents overflow file", CNID_EXTENTS, FORK_DATA, xfirst, &xt.ext, &xt.next);
  check_tree(&v, &xt);
  for (size_t i = 0; i < v.novf; i++)
    if (v.ovf[i].fnum == CNID_EXTENTS) problem(&v, "The extents overflow file has extents in its own tree");
  fork_extents(&v, "The catalog file", CNID_CATALOG, FORK_DATA, cfirst, &ct.ext, &ct.next);
  check_tree(&v, &ct);
  catalog(&v);
  bitmap(&v);

  free(xt.ext); free(xt.seen); free(xt.leaves);
  free(ct.ext); free(ct.seen); free(ct.leaves);
  free(v.owner); free(v.ovf); free(v.cat);
  return v.problems;
}
