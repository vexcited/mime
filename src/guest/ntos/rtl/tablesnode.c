#include "../ntos.h"

/*
 * red black and avl trees of RTL_BALANCED_NODE. the red bit and the avl balance live in the low bits of ParentValue;
 * the balance is 0, 1 for heavy right or 3 for heavy left. an encoded red black tree stores every link xored with the
 * address of the node that holds it, and its root and minimum xored with the address of the tree.
 */

#define FAST_FAIL_INVALID_BALANCED_TREE 0x1D

#define PARENT_BITS ((ULONG_PTR)3)

static void tree_check(bool ok)
{
    if (!ok)
        __fastfail(FAST_FAIL_INVALID_BALANCED_TREE);
}

static ULONG_PTR encode(bool encoded, PVOID holder, PVOID link)
{
    return encoded && link ? (ULONG_PTR)link ^ (ULONG_PTR)holder : (ULONG_PTR)link;
}

static bool rb_encoded(PRTL_RB_TREE tree)
{
    return (ULONG_PTR)tree->Min & 1;
}

static PRTL_BALANCED_NODE rb_child(bool encoded, PRTL_BALANCED_NODE node, ULONG side)
{
    return (PRTL_BALANCED_NODE)encode(encoded, node, node->Children[side]);
}

static void rb_set_child(bool encoded, PRTL_BALANCED_NODE node, ULONG side, PRTL_BALANCED_NODE child)
{
    node->Children[side] = (PRTL_BALANCED_NODE)encode(encoded, node, child);
}

static PRTL_BALANCED_NODE rb_parent(bool encoded, PRTL_BALANCED_NODE node)
{
    return (PRTL_BALANCED_NODE)encode(encoded, node, (PVOID)(node->ParentValue & ~PARENT_BITS));
}

static void rb_set_parent(bool encoded, PRTL_BALANCED_NODE node, PRTL_BALANCED_NODE parent)
{
    node->ParentValue = encode(encoded, node, parent) | (node->ParentValue & PARENT_BITS);
}

static bool rb_red(PRTL_BALANCED_NODE node)
{
    return node->ParentValue & 1;
}

static void rb_set_red(PRTL_BALANCED_NODE node, bool red)
{
    node->ParentValue = (node->ParentValue & ~(ULONG_PTR)1) | red;
}

static PRTL_BALANCED_NODE rb_root(PRTL_RB_TREE tree)
{
    return (PRTL_BALANCED_NODE)encode(rb_encoded(tree), tree, tree->Root);
}

static void rb_set_root(PRTL_RB_TREE tree, PRTL_BALANCED_NODE node)
{
    tree->Root = (PRTL_BALANCED_NODE)encode(rb_encoded(tree), tree, node);
}

static PRTL_BALANCED_NODE rb_min(PRTL_RB_TREE tree)
{
    ULONG_PTR value = (ULONG_PTR)tree->Min;
    if (!(value & 1))
        return (PRTL_BALANCED_NODE)value;
    return value == 1 ? nullptr : (PRTL_BALANCED_NODE)(value ^ ((ULONG_PTR)tree | 1));
}

static void rb_set_min(PRTL_RB_TREE tree, PRTL_BALANCED_NODE node)
{
    if (rb_encoded(tree))
        tree->Min = (PRTL_BALANCED_NODE)(encode(true, tree, node) | 1);
    else
        tree->Min = node;
}

/* puts node where old stood under parent, or at the root. */
static void rb_replace_child(PRTL_RB_TREE tree, bool encoded, PRTL_BALANCED_NODE parent, PRTL_BALANCED_NODE old,
                             PRTL_BALANCED_NODE node)
{
    if (!parent) {
        tree_check(rb_root(tree) == old);
        rb_set_root(tree, node);
    } else if (rb_child(encoded, parent, 1) == old) {
        rb_set_child(encoded, parent, 1, node);
    } else {
        tree_check(rb_child(encoded, parent, 0) == old);
        rb_set_child(encoded, parent, 0, node);
    }
}

/* the child of node on side takes its place, node going down on the other side. */
static void rb_rotate(PRTL_RB_TREE tree, bool encoded, PRTL_BALANCED_NODE node, ULONG side)
{
    PRTL_BALANCED_NODE child = rb_child(encoded, node, side);
    PRTL_BALANCED_NODE parent = rb_parent(encoded, node);
    tree_check(rb_parent(encoded, child) == node);
    rb_replace_child(tree, encoded, parent, node, child);
    rb_set_parent(encoded, child, parent);
    PRTL_BALANCED_NODE inner = rb_child(encoded, child, !side);
    if (inner) {
        tree_check(rb_parent(encoded, inner) == child);
        rb_set_parent(encoded, inner, node);
    }
    rb_set_child(encoded, node, side, inner);
    rb_set_child(encoded, child, !side, node);
    rb_set_parent(encoded, node, child);
}

void NTAPI RtlRbInsertNodeEx(PRTL_RB_TREE tree, PRTL_BALANCED_NODE parent, BOOLEAN right, PRTL_BALANCED_NODE node)
{
    bool encoded = rb_encoded(tree);
    ULONG side = right != 0;
    node->Children[0] = node->Children[1] = nullptr;
    if (!parent) {
        rb_set_root(tree, node);
        rb_set_min(tree, node);
        node->ParentValue = 0;
        return;
    }
    rb_set_child(encoded, parent, side, node);
    node->ParentValue = encode(encoded, node, parent) | 1;
    if (!side && rb_min(tree) == parent)
        rb_set_min(tree, node);

    PRTL_BALANCED_NODE grand;
    ULONG parent_side;
    for (;;) {
        if (!rb_red(parent))
            return;
        grand = rb_parent(encoded, parent);
        parent_side = rb_child(encoded, grand, 0) != parent;
        PRTL_BALANCED_NODE uncle = rb_child(encoded, grand, !parent_side);
        if (!uncle || !rb_red(uncle))
            break;
        rb_set_red(parent, false);
        rb_set_red(uncle, false);
        node = grand;
        parent = rb_parent(encoded, grand);
        if (!parent)
            return;
        rb_set_red(grand, true);
        side = rb_child(encoded, parent, 0) != grand;
    }
    if (side != parent_side) {
        rb_rotate(tree, encoded, parent, side);
        parent = node;
    }
    rb_rotate(tree, encoded, grand, parent_side);
    rb_set_red(grand, true);
    rb_set_red(parent, false);
}

/* a node with two children trades places with its successor, which leaves the tree in its stead. */
void NTAPI RtlRbRemoveNode(PRTL_RB_TREE tree, PRTL_BALANCED_NODE node)
{
    bool encoded = rb_encoded(tree);
    PRTL_BALANCED_NODE left = rb_child(encoded, node, 0), right = rb_child(encoded, node, 1);
    PRTL_BALANCED_NODE child, parent, gone;
    ULONG side;
    bool red;
    if (left && right) {
        gone = right;
        parent = right;
        side = 1;
        while (rb_child(encoded, gone, 0)) {
            parent = gone;
            gone = rb_child(encoded, gone, 0);
            side = 0;
        }
        child = rb_child(encoded, gone, 1);
        red = rb_red(gone);
        rb_set_child(encoded, gone, 0, left);
        tree_check(rb_parent(encoded, left) == node);
        rb_set_parent(encoded, left, gone);
        if (gone != right) {
            tree_check(rb_parent(encoded, right) == node);
            rb_set_parent(encoded, right, gone);
            rb_set_child(encoded, gone, 1, right);
            tree_check(rb_parent(encoded, gone) == parent);
        } else {
            parent = gone;
        }
        PRTL_BALANCED_NODE above = rb_parent(encoded, node);
        rb_set_parent(encoded, gone, above);
        rb_set_red(gone, rb_red(node));
        rb_replace_child(tree, encoded, above, node, gone);
    } else {
        gone = node;
        child = left ? left : right;
        parent = rb_parent(encoded, node);
        red = rb_red(node);
        if (!parent) {
            if (child)
                child->ParentValue = 0;
            tree_check(rb_root(tree) == node);
            rb_set_min(tree, child);
            rb_set_root(tree, child);
            return;
        }
        if (rb_child(encoded, parent, 1) == node) {
            side = 1;
        } else {
            tree_check(rb_child(encoded, parent, 0) == node);
            side = 0;
            if (rb_min(tree) == node)
                rb_set_min(tree, child ? child : parent);
        }
    }
    rb_set_child(encoded, parent, side, child);
    if (child) {
        /* the only child of a black node is red: it turns black in its place. */
        tree_check(rb_parent(encoded, child) == gone);
        child->ParentValue = encode(encoded, child, parent);
        return;
    }
    if (red)
        return;

    PRTL_BALANCED_NODE sibling;
    for (;;) {
        sibling = rb_child(encoded, parent, !side);
        if (rb_red(sibling)) {
            rb_rotate(tree, encoded, parent, !side);
            rb_set_red(sibling, false);
            rb_set_red(parent, true);
            sibling = rb_child(encoded, parent, !side);
        }
        PRTL_BALANCED_NODE first = rb_child(encoded, sibling, 0), second = rb_child(encoded, sibling, 1);
        if ((first && rb_red(first)) || (second && rb_red(second)))
            break;
        if (rb_red(parent)) {
            rb_set_red(parent, false);
            rb_set_red(sibling, true);
            return;
        }
        rb_set_red(sibling, true);
        PRTL_BALANCED_NODE up = parent;
        parent = rb_parent(encoded, up);
        if (!parent)
            return;
        side = rb_child(encoded, parent, 1) == up;
    }
    PRTL_BALANCED_NODE outer = rb_child(encoded, sibling, !side);
    if (!outer || !rb_red(outer)) {
        PRTL_BALANCED_NODE inner = rb_child(encoded, sibling, side);
        rb_set_red(inner, false);
        rb_rotate(tree, encoded, sibling, side);
        outer = sibling;
        sibling = inner;
    }
    rb_set_red(sibling, rb_red(parent));
    rb_set_red(parent, false);
    rb_set_red(outer, false);
    rb_rotate(tree, encoded, parent, !side);
}

/* takes the links of node as they are: the children are relinked as plain pointers, only the tree's own fields follow
 * its encoding. */
void NTAPI RtlRbReplaceNode(PRTL_RB_TREE tree, PRTL_BALANCED_NODE node, PRTL_BALANCED_NODE replacement)
{
    *replacement = *node;
    if (replacement->Children[0]) {
        PRTL_BALANCED_NODE left = replacement->Children[0];
        left->ParentValue = (ULONG_PTR)replacement | (left->ParentValue & PARENT_BITS);
    } else if (rb_min(tree) == node) {
        rb_set_min(tree, replacement);
    }
    if (replacement->Children[1]) {
        PRTL_BALANCED_NODE right = replacement->Children[1];
        right->ParentValue = (ULONG_PTR)replacement | (right->ParentValue & PARENT_BITS);
    }
    PRTL_BALANCED_NODE parent = (PRTL_BALANCED_NODE)(replacement->ParentValue & ~PARENT_BITS);
    if (parent) {
        if (parent->Children[0] == node)
            parent->Children[0] = replacement;
        else
            parent->Children[1] = replacement;
    } else {
        rb_set_root(tree, replacement);
    }
}

static PRTL_BALANCED_NODE avl_parent(PRTL_BALANCED_NODE node)
{
    return (PRTL_BALANCED_NODE)(node->ParentValue & ~PARENT_BITS);
}

static void avl_set_parent(PRTL_BALANCED_NODE node, PRTL_BALANCED_NODE parent)
{
    node->ParentValue = (ULONG_PTR)parent | (node->ParentValue & PARENT_BITS);
}

static UCHAR avl_balance(PRTL_BALANCED_NODE node)
{
    return node->ParentValue & PARENT_BITS;
}

static void avl_set_balance(PRTL_BALANCED_NODE node, UCHAR balance)
{
    node->ParentValue = (node->ParentValue & ~PARENT_BITS) | balance;
}

/* the child of node on side takes its place, node going down on the other side. */
static void avl_rotate(PRTL_AVL_TREE tree, PRTL_BALANCED_NODE node, ULONG side)
{
    PRTL_BALANCED_NODE child = node->Children[side];
    PRTL_BALANCED_NODE parent = avl_parent(node);
    tree_check(avl_parent(child) == node);
    if (!parent) {
        tree_check(tree->Root == node);
        tree->Root = child;
    } else if (parent->Children[1] == node) {
        parent->Children[1] = child;
    } else {
        tree_check(parent->Children[0] == node);
        parent->Children[0] = child;
    }
    avl_set_parent(child, parent);
    PRTL_BALANCED_NODE inner = child->Children[!side];
    if (inner) {
        tree_check(avl_parent(inner) == child);
        avl_set_parent(inner, node);
    }
    node->Children[side] = inner;
    child->Children[!side] = node;
    avl_set_parent(node, child);
}

/* the inner grandchild on side climbs over child and node, and is returned. */
static PRTL_BALANCED_NODE avl_double_rotate(PRTL_AVL_TREE tree, PRTL_BALANCED_NODE node, PRTL_BALANCED_NODE child,
                                            ULONG side)
{
    PRTL_BALANCED_NODE grand = child->Children[!side];
    avl_rotate(tree, child, !side);
    avl_rotate(tree, node, side);
    return grand;
}

/* after a double rotation the two nodes left below grand share its old lean between them. */
static void avl_settle(PRTL_BALANCED_NODE node, PRTL_BALANCED_NODE child, PRTL_BALANCED_NODE grand, UCHAR heavy)
{
    avl_set_balance(node, 0);
    avl_set_balance(child, 0);
    if (avl_balance(grand) == heavy)
        avl_set_balance(node, heavy ^ 2);
    else if (avl_balance(grand) == (heavy ^ 2))
        avl_set_balance(child, heavy);
    avl_set_balance(grand, 0);
}

void NTAPI RtlAvlInsertNodeEx(PRTL_AVL_TREE tree, PRTL_BALANCED_NODE parent, BOOLEAN right, PRTL_BALANCED_NODE node)
{
    ULONG side = right != 0;
    node->Children[0] = node->Children[1] = nullptr;
    node->ParentValue = (ULONG_PTR)parent;
    if (!parent) {
        tree->Root = node;
        return;
    }
    parent->Children[side] = node;
    PRTL_BALANCED_NODE child = node;
    UCHAR heavy;
    for (;;) {
        heavy = side ? 1 : 3;
        UCHAR balance = avl_balance(parent);
        if (balance) {
            if (balance != heavy) {
                avl_set_balance(parent, 0);
                return;
            }
            break;
        }
        avl_set_balance(parent, heavy);
        child = parent;
        parent = avl_parent(parent);
        if (!parent)
            return;
        side = parent->Children[0] != child;
    }
    if (avl_balance(child) == heavy) {
        avl_rotate(tree, parent, side);
        avl_set_balance(child, 0);
        avl_set_balance(parent, 0);
        return;
    }
    PRTL_BALANCED_NODE grand = avl_double_rotate(tree, parent, child, side);
    avl_settle(parent, child, grand, heavy);
}

/* a node with two children is replaced by its neighbour on its heavier side, which is unlinked in its stead. */
void NTAPI RtlAvlRemoveNode(PRTL_AVL_TREE tree, PRTL_BALANCED_NODE node)
{
    PRTL_BALANCED_NODE left = node->Children[0], right = node->Children[1], parent;
    /* the lean the shrinking of the subtree gives parent. */
    UCHAR lean;
    if (left && right) {
        PRTL_BALANCED_NODE gone, child;
        ULONG side;
        if (avl_balance(node) == 3) {
            gone = left;
            parent = left;
            side = 0;
            while (gone->Children[1]) {
                parent = gone;
                gone = gone->Children[1];
                side = 1;
            }
            child = gone->Children[0];
        } else {
            gone = right;
            parent = right;
            side = 1;
            while (gone->Children[0]) {
                parent = gone;
                gone = gone->Children[0];
                side = 0;
            }
            child = gone->Children[1];
        }
        gone->Children[0] = left;
        gone->Children[1] = right;
        tree_check(avl_parent(left) == node);
        avl_set_parent(left, gone);
        tree_check(avl_parent(right) == node);
        avl_set_parent(right, gone);
        tree_check(avl_parent(gone) == parent);
        parent->Children[side] = child;
        if (child) {
            tree_check(child->ParentValue == (ULONG_PTR)gone);
            child->ParentValue = (ULONG_PTR)parent;
        }
        gone->ParentValue = node->ParentValue;
        lean = side ? 3 : 1;
        PRTL_BALANCED_NODE above = avl_parent(node);
        if (!above) {
            tree_check(tree->Root == node);
            tree->Root = gone;
        } else {
            ULONG slot = above->Children[1] == node;
            tree_check(above->Children[slot] == node);
            above->Children[slot] = gone;
        }
    } else {
        PRTL_BALANCED_NODE child = left ? left : right;
        parent = avl_parent(node);
        if (child) {
            tree_check(child->ParentValue == (ULONG_PTR)node);
            child->ParentValue = (ULONG_PTR)parent;
        }
        if (!parent) {
            tree_check(tree->Root == node);
            tree->Root = child;
            return;
        }
        if (parent->Children[1] == node) {
            lean = 3;
            parent->Children[1] = child;
        } else {
            tree_check(parent->Children[0] == node);
            lean = 1;
            parent->Children[0] = child;
        }
    }

    for (;;) {
        UCHAR balance = avl_balance(parent);
        PRTL_BALANCED_NODE top = parent;
        if (balance == (lean ^ 2)) {
            avl_set_balance(parent, 0);
        } else if (!balance) {
            avl_set_balance(parent, lean);
            return;
        } else {
            ULONG side = lean == 1;
            PRTL_BALANCED_NODE child = parent->Children[side];
            UCHAR child_balance = avl_balance(child);
            if (child_balance == (lean ^ 2)) {
                top = avl_double_rotate(tree, parent, child, side);
                avl_settle(parent, child, top, balance);
            } else {
                avl_rotate(tree, parent, side);
                if (!child_balance) {
                    avl_set_balance(child, lean ^ 2);
                    return;
                }
                avl_set_balance(child, 0);
                avl_set_balance(parent, 0);
                top = child;
            }
        }
        PRTL_BALANCED_NODE above = avl_parent(top);
        if (!above)
            return;
        lean = above->Children[1] == top ? 3 : 1;
        parent = above;
    }
}
