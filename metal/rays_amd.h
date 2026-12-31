/*
 * SPDX-License-Identifier: MIT
 * Metal acceleration structures in the format that RDNA4's ray accelerators read. Part of rays.h, for AMD cards.
 *
 * The format is Mesa's (src/amd/vulkan/bvh, MIT). A node's number is where it is, in units of eight bytes from its tree's root, with its
 * kind in the lowest bits: 0 a leaf (triangles, or a box), 5 a box node, 6 an instance. All of them have 128 bytes.
 *
 *   box node: first child node and first leaf (numbers without the kind) | parent | where its grid starts, 3 floats | exponents of the
 *     grid's size, and the children less one in the highest 4 bits | 0x7f | 8 children of 12 bytes: least and greatest x, y, z in 4096ths of
 *     that size; the highest bytes are flags, a mask, and the kind with the size in 128 bytes. The children that are nodes come first.
 *   leaf: a string of bits. How long the numbers are, 18 whole floats for two triangles' corners, their numbers in the middle, and at the end
 *     which corners each has. A box has six floats, and the same corner twice.
 *   instance: world to object, 3 rows of 4 | the root of its tree / 8 and flags | parent | its number and mask | a box node's words from the
 *     grid's start on, with four children: the card looks at the whole tree's box at once.
 */
enum { WF_AMD_NODE = 128, WF_AMD_WIDE = 8, WF_AMD_BOX = 5, WF_AMD_INSTANCE = 6, WF_AMD_MIDDLE = 704 };
#define WF_AMD_NONE 0xffffffffu
#define WF_AMD_BOTH_SIDES (1ull << 56) /* an instance's flags: triangles count from both sides, the kernel culls by Metal's rules */

struct wf_amd_child { struct rays_box b; uint32_t is, second; }; /* second: another triangle in the same leaf */
struct wf_amd_wide { uint32_t node, parent; };

struct wf_amd_grid { double size[3]; float start[3]; uint32_t exponents; };
static struct wf_amd_grid wf_amd_grid(const struct rays_box *all) {
    struct wf_amd_grid g = {.exponents = 0};
    for (int k = 0; k < 3; k++) {
        const double lo = all->lo[k] <= all->hi[k] ? all->lo[k] : 0, hi = all->lo[k] <= all->hi[k] ? all->hi[k] : 0;
        /* never nothing: a flat box still has a grid, of steps that count where it is */
        double wide = fmax(hi - lo, fmax(fmax(fabs(lo), fabs(hi)) * 0x1p-20, 0x1p-100));
        int e = ilogb(wide);
        if (ldexp(1, e) < wide) e++;
        if (e > 127) e = 127;
        g.size[k] = ldexp(1, e), g.start[k] = (float)lo;
        g.exponents |= (uint32_t)(e + 127) << (8 * k);
    }
    return g;
}
static void wf_amd_child_words(uint32_t *w, const struct wf_amd_grid *g, const struct rays_box *b, uint32_t kind, uint32_t size, uint32_t mask) {
    uint32_t lo[3], hi[3];
    for (int k = 0; k < 3; k++) {
        const double from = floor((b->lo[k] - (double)g->start[k]) / g->size[k] * 4096), to = ceil((b->hi[k] - (double)g->start[k]) / g->size[k] * 4096) - 1;
        lo[k] = from < 0 ? 0 : from > 4095 ? 4095 : (uint32_t)from;
        hi[k] = to < lo[k] ? lo[k] : to > 4095 ? 4095 : (uint32_t)to;
    }
    w[0] = lo[0] | lo[1] << 12;
    w[1] = lo[2] | hi[0] << 12 | mask << 24;
    w[2] = hi[1] | hi[2] << 12 | kind << 24 | size << 28;
}
static void wf_amd_no_child(uint32_t *w) { w[0] = 0xffffffffu, w[1] = 0xfff, w[2] = 0; }

/* `n` bits of v from bit `at` on; the words were 0 */
static uint32_t wf_amd_bits(uint32_t *w, uint32_t at, uint32_t v, uint32_t n) {
    const uint64_t x = (uint64_t)v << (at & 31);
    w[at / 32] |= (uint32_t)x;
    if (x >> 32) w[at / 32 + 1] |= (uint32_t)(x >> 32);
    return at + n;
}
/* one or two triangles (9 floats each), or a box (6 floats) */
static void wf_amd_leaf(uint32_t *w, int box, const float *a, uint32_t a_number, const float *b, uint32_t b_number) {
    const uint32_t bits = box ? 0 : 31;
    uint32_t at = 0;
    for (int k = 0; k < 3; k++) at = wf_amd_bits(w, at, bits, 5);
    at = wf_amd_bits(w, at, 0, 5);
    at = wf_amd_bits(w, at, 14, 4), at = wf_amd_bits(w, at, 14, 4); /* geometry numbers, all 0: 28 bits */
    at = wf_amd_bits(w, at, 0, 3); /* one pair */
    at = wf_amd_bits(w, at, 0, 1); /* floats */
    at = wf_amd_bits(w, at, 28, 5), at = wf_amd_bits(w, at, 28, 5); /* the triangles' numbers */
    at = wf_amd_bits(w, at, WF_AMD_MIDDLE, 10);
    for (int i = 0; i < 2; i++) {
        const float *v = i ? b : a;
        for (int k = 0; v && k < (box ? 6 : 9); k++) {
            const float x = v[k] + 0.0f;
            uint32_t word;
            memcpy(&word, &x, 4);
            at = wf_amd_bits(w, at, word, 32);
        }
    }
    wf_amd_bits(w, WF_AMD_MIDDLE, a_number, 28);
    if (b) wf_amd_bits(w, WF_AMD_MIDDLE + 28, b_number, 28);
    at = wf_amd_bits(w, 1024 - 29, 1, 1); /* the last pair */
    at = wf_amd_bits(w, at, 0, 1), at = wf_amd_bits(w, at, b != NULL, 1);
    for (uint32_t k = 0; k < 3; k++) at = wf_amd_bits(w, at, b ? 3 + k : 0, 4);
    at = wf_amd_bits(w, at, 0, 1), at = wf_amd_bits(w, at, !box, 1);
    at = wf_amd_bits(w, at, box ? 15 : 0, 4), at = wf_amd_bits(w, at, box ? 15 : 1, 4), at = wf_amd_bits(w, at, box ? 0 : 2, 4);
}

/* What the leaves of a tree are made from, by the refs' `prim` */
struct wf_amd_leaves {
    float (*corners)[9];      /* triangles; NULL: boxes, or instances */
    const uint32_t *numbers;  /* the primitives'; NULL: instances */
    const struct wf_rays_instance_in *in; /* of instance prim / 2, which of its roots: prim & 1 */
    const uint8_t *bits;      /* the instances' masks */
    const struct rays_box *moving; /* what the instances that move go through, in the world */
};
static int wf_amd_leaf_children(const struct air_rays_node *n) {
    return n->child0 != AIR_RAYS_NO_CHILD && n->child1 != AIR_RAYS_NO_CHILD && n->child0 & AIR_RAYS_IS_LEAF && n->child1 & AIR_RAYS_IS_LEAF;
}
static int wf_amd_children(const struct air_rays_node *tree, uint32_t node, int pairs, struct wf_amd_child *c) {
    struct wf_rays_child two[2];
    const int k = wf_rays_children(&tree[node], two);
    for (int i = 0; i < k; i++) {
        c[i] = (struct wf_amd_child){two[i].b, two[i].is, WF_AMD_NONE};
        if (!pairs || two[i].is & AIR_RAYS_IS_LEAF || !wf_amd_leaf_children(&tree[two[i].is])) continue;
        c[i].is = tree[two[i].is].child0, c[i].second = tree[two[i].is].child1;
    }
    return k;
}
static uint8_t wf_amd_below(uint32_t is, const uint8_t *bits, const uint8_t *masks) {
    return is == AIR_RAYS_NO_CHILD ? 0 : is & AIR_RAYS_IS_LEAF ? bits[(is & ~AIR_RAYS_IS_LEAF) / 2] : masks[is];
}
struct wf_amd_write { uint8_t *p; uint64_t to; const struct wf_amd_leaves *from; uint32_t (*leaves)[3]; const struct rays_box *boxes; };
static void wf_amd_write(void *with, int part, uint32_t first, uint32_t end) {
    const struct wf_amd_write *j = (const struct wf_amd_write *)with;
    const struct wf_amd_leaves *from = j->from;
    uint32_t (*const leaves)[3] = j->leaves;
    (void)part;
    for (uint32_t i = first; i < end; i++) {
        uint32_t w[32] = {0};
        const uint32_t a = leaves[i][0], b = leaves[i][1];
        if (from->corners) {
            wf_amd_leaf(w, 0, from->corners[a], from->numbers[a], b == WF_AMD_NONE ? NULL : from->corners[b], b == WF_AMD_NONE ? 0 : from->numbers[b]);
        } else if (from->numbers) {
            float box[6];
            memcpy(box, j->boxes[a].lo, 12), memcpy(box + 3, j->boxes[a].hi, 12);
            wf_amd_leaf(w, 1, box, from->numbers[a], NULL, 0);
        } else {
            const struct wf_rays_instance_in *in = &from->in[a / 2];
            struct wf_rays_record r;
            memcpy(&r, j->p + a / 2 * sizeof r, sizeof r); /* the records are at 0 */
            memcpy(w, r.to_object, sizeof r.to_object);
            const uint64_t tree_at = in->shape->roots[a & 1] >> 3 | WF_AMD_BOTH_SIDES;
            w[12] = (uint32_t)tree_at, w[13] = (uint32_t)(tree_at >> 32);
            w[14] = leaves[i][2];
            w[15] = a / 2 | (uint32_t)from->bits[a / 2] << 24;
            const struct rays_box *box = r.flags & WF_RAYS_MOVING ? &from->moving[a / 2] : &in->shape->box;
            const struct wf_amd_grid g = wf_amd_grid(box);
            memcpy(w + 16, g.start, 12);
            w[19] = g.exponents;
            wf_amd_child_words(w + 20, &g, box, WF_AMD_BOX, 0, 0xff);
            for (int k = 1; k < 4; k++) wf_amd_no_child(w + 20 + 3 * k);
        }
        memcpy(j->p + j->to + (uint64_t)i * WF_AMD_NODE, w, sizeof w);
    }
}
/* The tree over the refs. Returns where its root is, UINT64_MAX without memory. */
static uint64_t wf_amd_tree(struct wf_rays_bytes *out, struct rays_ref *refs, uint32_t n, const struct wf_amd_leaves *from) {
    struct air_rays_node *tree = NULL;
    const int instances = !from->numbers, triangles = from->corners != NULL;
    struct rays_box *boxes = NULL; /* by prim: building the tree sorts the refs */
    uint32_t prims = 0;
    if (!instances && !triangles) {
        for (uint32_t i = 0; i < n; i++) prims = refs[i].prim >= prims ? refs[i].prim + 1 : prims;
        if (!(boxes = (struct rays_box *)malloc(((size_t)prims + 1) * sizeof *boxes))) return UINT64_MAX;
        for (uint32_t i = 0; i < n; i++) boxes[refs[i].prim] = refs[i].b;
    }
    const uint32_t nodes = rays_hierarchy(refs, n, 1, &tree);
    if (!nodes) return free(boxes), UINT64_MAX;
    /* children come after their parents, so all masks are there from the last one up */
    uint8_t *masks = (uint8_t *)calloc(nodes, 1);
    for (uint32_t i = nodes; i-- && masks && instances;)
        masks[i] = wf_amd_below(tree[i].child0, from->bits, masks) | wf_amd_below(tree[i].child1, from->bits, masks);
    /* A leaf needs no more than one place, and a node has two children or more, but for the root */
    struct wf_amd_wide *wide = (struct wf_amd_wide *)malloc(((size_t)n + 1) * sizeof *wide);
    uint32_t (*leaves)[3] = (uint32_t(*)[3])malloc(((size_t)n + 1) * sizeof *leaves);
    uint32_t (*words)[32] = (uint32_t(*)[32])malloc(((size_t)n + 1) * sizeof *words);
    uint32_t count = 1, placed = 0;
    int ok = masks && wide && leaves && words;
    if (ok) wide[0] = (struct wf_amd_wide){0, WF_AMD_NONE};
    for (uint32_t at = 0; at < count && ok; at++) {
        struct wf_amd_child c[WF_AMD_WIDE];
        int k = wf_amd_children(tree, wide[at].node, triangles, c);
        while (k < WF_AMD_WIDE) { /* the biggest child is replaced with its own as long as there is room */
            int most = -1;
            float area = -1;
            for (int i = 0; i < k; i++)
                if (!(c[i].is & AIR_RAYS_IS_LEAF) && rays_area(&c[i].b) > area) area = rays_area(&c[i].b), most = i;
            if (most < 0) break;
            struct wf_amd_child two[2];
            const int more = wf_amd_children(tree, c[most].is, triangles, two);
            c[most] = c[--k];
            for (int i = 0; i < more; i++) c[k++] = two[i];
        }
        struct rays_box all = rays_nothing;
        for (int i = 0; i < k; i++) rays_grow(&all, &c[i].b);
        const struct wf_amd_grid g = wf_amd_grid(&all);
        uint32_t *w = words[at], me = at * (WF_AMD_NODE / 8) | WF_AMD_BOX, to = 0;
        memset(w, 0, sizeof *words);
        w[0] = count * (WF_AMD_NODE / 8);
        w[1] = placed; /* until all nodes are known */
        w[2] = wide[at].parent;
        memcpy(w + 3, g.start, 12);
        w[6] = g.exponents | (uint32_t)(k ? k - 1 : 0) << 28;
        w[7] = 0x7f;
        for (int leaf = 0; leaf < 2; leaf++)
            for (int i = 0; i < k; i++) {
                if ((c[i].is & AIR_RAYS_IS_LEAF ? 1 : 0) != leaf) continue;
                const uint32_t is = c[i].is & ~AIR_RAYS_IS_LEAF;
                const uint8_t mask = !instances ? 0xff : leaf ? from->bits[is / 2] : masks[is];
                wf_amd_child_words(w + 8 + 3 * to++, &g, &c[i].b, !leaf ? WF_AMD_BOX : instances ? WF_AMD_INSTANCE : 0, 1, mask);
                if (leaf) {
                    leaves[placed][0] = is, leaves[placed][1] = c[i].second == WF_AMD_NONE ? WF_AMD_NONE : c[i].second & ~AIR_RAYS_IS_LEAF;
                    leaves[placed++][2] = me;
                } else {
                    wide[count++] = (struct wf_amd_wide){is, me};
                }
            }
        while (to < WF_AMD_WIDE) wf_amd_no_child(w + 8 + 3 * to++);
    }
    uint64_t root = UINT64_MAX;
    if (ok && (uint64_t)count + placed < 1u << 28) root = wf_rays_room(out, ((uint64_t)count + placed) * WF_AMD_NODE);
    if (root != UINT64_MAX) {
        for (uint32_t i = 0; i < count; i++) words[i][1] = (count + words[i][1]) * (WF_AMD_NODE / 8);
        memcpy(out->p + root, words, (size_t)count * sizeof *words);
    }
    if (root != UINT64_MAX) {
        struct wf_amd_write job = {out->p, root + (uint64_t)count * WF_AMD_NODE, from, leaves, boxes};
        rays_parts(placed, rays_threads(placed), wf_amd_write, &job);
    }
    free(boxes);
    free(tree);
    free(masks);
    free(wide);
    free(leaves);
    free(words);
    return root;
}
