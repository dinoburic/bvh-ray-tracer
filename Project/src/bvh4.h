#ifndef BVH4_H
#define BVH4_H
//==============================================================================================
// 4-WIDE BVH (BVH4) WITH AN OPTIONAL AVX2 BOX TEST, AND THE CHOICE OF THE BVH (--bvh)
//
// The binary BVH (bvh.h) has 2 children per node: a ray tests 2 boxes per node, and the tree is
// log2(N) levels deep. A BVH4 node has up to 4 children, so the tree is about half as deep, and
// the 4 child boxes of a node can be tested with ONE set of SIMD instructions: one ray against
// 4 boxes, every one of the 4 slots of an AVX2 register (4 doubles) does useful work.
//
// --bvh selects the BVH of every scene before the scene is built (make_bvh() below):
//   binary     bvh_node from bvh.h, unchanged (the baseline)
//   bvh4       this file, child boxes tested one after another (scalar code)
//   bvh4-simd  this file, all 4 child boxes tested at once with AVX2
// bvh4 and bvh4-simd build the SAME tree and traverse it the SAME way; only the box test
// differs, so bvh4 -> bvh4-simd measures the SIMD alone, binary -> bvh4 the new structure.
//
// BUILDING. The tree is built with exactly the rules of the binary BVH (split the objects
// sorted along the longest axis in the middle, 1 or 2 objects in a leaf), so both start from the
// same tree. That binary tree is then collapsed: a node takes its 2 children, and while it has
// fewer than 4 it replaces the inner child with the largest surface area by that child's 2
// children. Nodes are stored in one flat array (no shared_ptr, no virtual call per node), and
// the boxes are stored "by axis" (structure of arrays): lo[x][0..3], lo[y][0..3], ..., so the 4
// values of one axis are next to each other and are loaded into one AVX2 register.
//
// TRAVERSAL (the same for bvh4 and bvh4-simd). A small stack on the thread's own stack holds
// the children still to visit, each with the distance where the ray enters its box. The hit
// children of a node are pushed far-to-near, so the nearest one is visited first; that finds
// the closest hit early, and a child whose box starts behind the closest hit so far is skipped.
// Objects (spheres, boxes, ...) are tested through their normal hit().
//
// THE SIMD BOX TEST gives bit for bit the same result as the scalar one: the same formula
// (box - origin) * (1 / direction), and the operands of min/max are ordered so that they choose
// exactly what the if/else of the scalar test chooses, also for NaN (ray parallel to a side).
// So bvh4 and bvh4-simd render exactly the same image. Compiled only with AVX2 (__AVX2__, see
// ENABLE_AVX2 in CMakeLists.txt); otherwise --bvh bvh4-simd is not available.
//
// Read-only while rendering: any number of threads can trace rays through it at the same time.
//==============================================================================================

#include "aabb.h"
#include "bvh.h"
#include "hittable.h"
#include "hittable_list.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(__AVX2__)
#include <immintrin.h>
#endif


//----------------------------------------------------------------------------------------------
// Which BVH the scenes use (--bvh)
//----------------------------------------------------------------------------------------------

enum class bvh_kind { binary, bvh4, bvh4_simd };

// True if this build can run --bvh bvh4-simd (compiled with AVX2).
inline bool bvh4_simd_available() {
#if defined(__AVX2__)
    return true;
#else
    return false;
#endif
}

inline bool parse_bvh_kind(const std::string& name, bvh_kind& kind) {
    if      (name == "binary")    kind = bvh_kind::binary;
    else if (name == "bvh4")      kind = bvh_kind::bvh4;
    else if (name == "bvh4-simd") kind = bvh_kind::bvh4_simd;
    else return false;
    return true;
}

inline const char* bvh_kind_name(bvh_kind kind) {
    switch (kind) {
        case bvh_kind::bvh4:      return "bvh4";
        case bvh_kind::bvh4_simd: return "bvh4-simd";
        default:                  return "binary";
    }
}

// The BVH that make_bvh() builds. Set it (from --bvh) BEFORE the scene is built; default binary.
inline bvh_kind& selected_bvh_kind() {
    static bvh_kind kind = bvh_kind::binary;
    return kind;
}


//----------------------------------------------------------------------------------------------
// BVH4
//----------------------------------------------------------------------------------------------

class bvh4 : public hittable {
  public:
    // Builds the tree over the objects of `list` (a copy, like bvh_node). use_simd = true needs
    // an AVX2 build (bvh4_simd_available()); without AVX2 the scalar test is used.
    bvh4(hittable_list list, bool use_simd)
      : use_simd(use_simd && bvh4_simd_available())
    {
        std::vector<shared_ptr<hittable>>& objects = list.objects;
        bbox = aabb::empty;
        if (objects.empty())
            return;

        std::vector<build_node> tree;
        tree.reserve(2 * objects.size());
        int root = build_binary(objects, 0, objects.size(), tree);
        bbox = tree[size_t(root)].box;

        // build_binary() sorted `objects`; a leaf refers to its object by its final position.
        primitives = objects;
        primitive_ptrs.reserve(primitives.size());
        for (const auto& p : primitives)
            primitive_ptrs.push_back(p.get());

        nodes.reserve(objects.size());
        if (tree[size_t(root)].prim >= 0) {
            // A single object: one node with one child.
            bvh4_node node = empty_node();
            set_child(node, 0, tree[size_t(root)], ~tree[size_t(root)].prim);
            node.count = 1;
            nodes.push_back(node);
        } else {
            collapse(root, tree, 1);
        }

        // The traversal stack holds at most 1 + 3 * depth entries (every visited node replaces
        // itself with at most 4 children). Median splits give depth <= log2(objects).
        if (1 + 3 * depth > stack_size) {
            std::cerr << "bvh4: tree too deep (" << depth << " levels)\n";
            std::abort();
        }
    }

    bool hit(const ray& r, interval ray_t, hit_record& rec) const override {
        if (nodes.empty())
            return false;
#if defined(__AVX2__)
        if (use_simd)
            return traverse<true>(r, ray_t, rec);
#endif
        return traverse<false>(r, ray_t, rec);
    }

    aabb bounding_box() const override { return bbox; }

  private:
    // One node of the final tree: the boxes of up to 4 children, by axis ([axis][slot]).
    // child[k] >= 0: index of a node in `nodes`; child[k] < 0: object ~child[k].
    struct bvh4_node {
        double lo[3][4];
        double hi[3][4];
        int    child[4];
        int    count;      // used slots, 1..4 (slots >= count are ignored)
    };

    // Temporary binary tree, built exactly like bvh_node.
    struct build_node {
        aabb box;
        int  left  = -1;
        int  right = -1;
        int  prim  = -1;   // >= 0: a leaf holding object `prim`
    };

    // The ray, prepared once per traversal.
    struct ray_data {
        double orig[3];
        double inv[3];     // 1 / direction, the same value aabb::hit_scalar computes
    };

    // Child of the stack: node (>= 0) or object (< 0), and where the ray enters its box.
    struct stack_entry {
        int    child;
        double t_enter;
    };

    static const int stack_size = 256;

    std::vector<bvh4_node>            nodes;          // nodes[0] = root
    std::vector<shared_ptr<hittable>> primitives;     // owns the objects
    std::vector<const hittable*>      primitive_ptrs; // the same, without shared_ptr
    aabb bbox;
    bool use_simd;
    int  depth = 0;

    // --- Building --------------------------------------------------------------------------

    static bool box_compare(const shared_ptr<hittable>& a, const shared_ptr<hittable>& b,
                            int axis) {
        return a->bounding_box().axis_interval(axis).min < b->bounding_box().axis_interval(axis).min;
    }

    // The same splits as bvh_node: bounding box of the span, sort along its longest axis,
    // split in the middle; a span of 1 is a leaf, a span of 2 is a node with 2 leaves.
    static int build_binary(std::vector<shared_ptr<hittable>>& objects, size_t start, size_t end,
                            std::vector<build_node>& tree) {
        aabb box = aabb::empty;
        for (size_t i = start; i < end; i++)
            box = aabb(box, objects[i]->bounding_box());

        const int index = int(tree.size());
        tree.push_back(build_node());
        tree[size_t(index)].box = box;

        const size_t span = end - start;
        if (span == 1) {
            tree[size_t(index)].prim = int(start);
            return index;
        }

        int left, right;
        if (span == 2) {
            left  = make_leaf(objects, start, tree);
            right = make_leaf(objects, start + 1, tree);
        } else {
            const int axis = box.longest_axis();
            auto comparator = (axis == 0) ? box_x_compare
                            : (axis == 1) ? box_y_compare
                                          : box_z_compare;
            std::sort(objects.begin() + start, objects.begin() + end, comparator);
            const size_t mid = start + span / 2;
            left  = build_binary(objects, start, mid, tree);
            right = build_binary(objects, mid, end, tree);
        }
        tree[size_t(index)].left  = left;    // by index: push_back may have moved `tree`
        tree[size_t(index)].right = right;
        return index;
    }

    static int make_leaf(std::vector<shared_ptr<hittable>>& objects, size_t i,
                         std::vector<build_node>& tree) {
        build_node leaf;
        leaf.box  = objects[i]->bounding_box();
        leaf.prim = int(i);
        tree.push_back(leaf);
        return int(tree.size()) - 1;
    }

    static bool box_x_compare(const shared_ptr<hittable>& a, const shared_ptr<hittable>& b) {
        return box_compare(a, b, 0);
    }
    static bool box_y_compare(const shared_ptr<hittable>& a, const shared_ptr<hittable>& b) {
        return box_compare(a, b, 1);
    }
    static bool box_z_compare(const shared_ptr<hittable>& a, const shared_ptr<hittable>& b) {
        return box_compare(a, b, 2);
    }

    static double surface_area(const aabb& b) {
        const double dx = b.x.size(), dy = b.y.size(), dz = b.z.size();
        return 2 * (dx * dy + dy * dz + dz * dx);
    }

    static bvh4_node empty_node() {
        bvh4_node node;
        for (int axis = 0; axis < 3; axis++)
            for (int k = 0; k < 4; k++)
                node.lo[axis][k] = node.hi[axis][k] = 0;
        for (int k = 0; k < 4; k++)
            node.child[k] = 0;
        node.count = 0;
        return node;
    }

    static void set_child(bvh4_node& node, int slot, const build_node& b, int child) {
        for (int axis = 0; axis < 3; axis++) {
            node.lo[axis][slot] = b.box.axis_interval(axis).min;
            node.hi[axis][slot] = b.box.axis_interval(axis).max;
        }
        node.child[slot] = child;
    }

    // Turns the inner binary node `b` (and everything below it) into BVH4 nodes; returns the
    // index of its node in `nodes`. `level` = depth of this node (root = 1).
    int collapse(int b, const std::vector<build_node>& tree, int level) {
        if (level > depth) depth = level;

        // Start with the 2 children; while there are fewer than 4, open the inner child with
        // the largest surface area (it is hit most often) into its 2 children, in place, so the
        // left-to-right order of the binary tree is kept.
        int slots[4] = { tree[size_t(b)].left, tree[size_t(b)].right, -1, -1 };
        int count = 2;
        while (count < 4) {
            int best = -1;
            double best_area = -1;
            for (int k = 0; k < count; k++) {
                const build_node& c = tree[size_t(slots[k])];
                if (c.prim < 0 && surface_area(c.box) > best_area) {
                    best = k;
                    best_area = surface_area(c.box);
                }
            }
            if (best < 0) break;   // all children are objects

            const build_node& open = tree[size_t(slots[best])];
            for (int k = count; k > best + 1; k--)
                slots[k] = slots[k - 1];
            slots[best]     = open.left;
            slots[best + 1] = open.right;
            count++;
        }

        const int index = int(nodes.size());
        nodes.push_back(empty_node());
        nodes[size_t(index)].count = count;

        for (int k = 0; k < count; k++) {
            const build_node& c = tree[size_t(slots[k])];
            const int child = (c.prim >= 0) ? ~c.prim : collapse(slots[k], tree, level + 1);
            set_child(nodes[size_t(index)], k, c, child);   // by index: `nodes` may have moved
        }
        return index;
    }

    // --- Box tests: which of the node's boxes does the ray hit inside [t_min, t_max]? ---------
    // Bit k of the result is set if it hits box k; then t_enter[k] = where it enters the box.

    // Scalar: the 4 boxes one after another, the same slab test as aabb::hit_scalar.
    static int boxes_hit_scalar(const bvh4_node& n, const ray_data& rd, double t_min,
                                double t_max, double t_enter[4]) {
        int mask = 0;
        for (int k = 0; k < n.count; k++) {
            double t_lo = t_min, t_hi = t_max;
            bool hit = true;
            for (int axis = 0; axis < 3; axis++) {
                const double t0 = (n.lo[axis][k] - rd.orig[axis]) * rd.inv[axis];
                const double t1 = (n.hi[axis][k] - rd.orig[axis]) * rd.inv[axis];
                if (t0 < t1) {
                    if (t0 > t_lo) t_lo = t0;
                    if (t1 < t_hi) t_hi = t1;
                } else {
                    if (t1 > t_lo) t_lo = t1;
                    if (t0 < t_hi) t_hi = t0;
                }
                if (t_hi <= t_lo) { hit = false; break; }
            }
            if (hit) {
                mask |= 1 << k;
                t_enter[k] = t_lo;
            }
        }
        return mask;
    }

#if defined(__AVX2__)
    // AVX2: one ray against all 4 boxes at once, one register = one axis of the 4 boxes.
    // _mm256_min_pd(a, b) = (a < b) ? a : b and _mm256_max_pd(a, b) = (a > b) ? a : b, per slot,
    // so with these operand orders every step chooses what the scalar if/else chooses.
    static int boxes_hit_simd(const bvh4_node& n, const ray_data& rd, double t_min,
                              double t_max, double t_enter[4]) {
        __m256d t_lo = _mm256_set1_pd(t_min);
        __m256d t_hi = _mm256_set1_pd(t_max);

        for (int axis = 0; axis < 3; axis++) {
            const __m256d orig = _mm256_set1_pd(rd.orig[axis]);   // the same in all 4 slots
            const __m256d inv  = _mm256_set1_pd(rd.inv[axis]);
            const __m256d t0 = _mm256_mul_pd(_mm256_sub_pd(_mm256_loadu_pd(n.lo[axis]), orig), inv);
            const __m256d t1 = _mm256_mul_pd(_mm256_sub_pd(_mm256_loadu_pd(n.hi[axis]), orig), inv);

            const __m256d near_t = _mm256_min_pd(t0, t1);   // t0 < t1 ? t0 : t1
            const __m256d far_t  = _mm256_max_pd(t1, t0);   // t0 < t1 ? t1 : t0
            t_lo = _mm256_max_pd(near_t, t_lo);              // if (near > t_lo) t_lo = near
            t_hi = _mm256_min_pd(far_t, t_hi);               // if (far  < t_hi) t_hi = far
        }

        // Hit where t_lo < t_hi (= not t_hi <= t_lo); unused slots are masked off.
        const int mask = _mm256_movemask_pd(_mm256_cmp_pd(t_lo, t_hi, _CMP_LT_OQ))
                       & ((1 << n.count) - 1);
        _mm256_storeu_pd(t_enter, t_lo);
        return mask;
    }
#endif

    // --- Traversal ---------------------------------------------------------------------------

    template <bool Simd>
    bool traverse(const ray& r, interval ray_t, hit_record& rec) const {
        ray_data rd;
        for (int axis = 0; axis < 3; axis++) {
            rd.orig[axis] = r.origin()[axis];
            rd.inv[axis]  = 1.0 / r.direction()[axis];
        }

        stack_entry stack[stack_size];
        int sp = 0;
        stack[sp++] = { 0, ray_t.min };   // the root node

        double closest = ray_t.max;
        bool hit_anything = false;

        while (sp > 0) {
            const stack_entry e = stack[--sp];
            if (e.t_enter >= closest)
                continue;   // its box starts behind the closest hit found so far

            if (e.child < 0) {
                if (primitive_ptrs[size_t(~e.child)]->hit(r, interval(ray_t.min, closest), rec)) {
                    hit_anything = true;
                    closest = rec.t;
                }
                continue;
            }

            const bvh4_node& n = nodes[size_t(e.child)];
            double t_enter[4];
#if defined(__AVX2__)
            const int mask = Simd ? boxes_hit_simd(n, rd, ray_t.min, closest, t_enter)
                                  : boxes_hit_scalar(n, rd, ray_t.min, closest, t_enter);
#else
            const int mask = boxes_hit_scalar(n, rd, ray_t.min, closest, t_enter);
#endif
            if (mask == 0)
                continue;

            // The hit children sorted far-to-near (insertion sort of at most 4), then pushed in
            // that order, so the nearest is on top of the stack and is visited first.
            int    order[4];
            double t_order[4];
            int m = 0;
            for (int k = 0; k < n.count; k++) {
                if (!(mask & (1 << k))) continue;
                int pos = m++;
                while (pos > 0 && t_order[pos - 1] < t_enter[k]) {
                    order[pos]   = order[pos - 1];
                    t_order[pos] = t_order[pos - 1];
                    pos--;
                }
                order[pos]   = k;
                t_order[pos] = t_enter[k];
            }
            for (int i = 0; i < m; i++)
                stack[sp++] = { n.child[order[i]], t_order[i] };
        }
        return hit_anything;
    }
};


//----------------------------------------------------------------------------------------------
// make_bvh: the BVH chosen with --bvh (selected_bvh_kind()) over the objects of `list`
//----------------------------------------------------------------------------------------------

inline shared_ptr<hittable> make_bvh(const hittable_list& list) {
    switch (selected_bvh_kind()) {
        case bvh_kind::bvh4:      return make_shared<bvh4>(list, false);
        case bvh_kind::bvh4_simd: return make_shared<bvh4>(list, true);
        default:                  return make_shared<bvh_node>(list);
    }
}


#endif
