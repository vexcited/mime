#include "../ntos.h"

#ifndef STATUS_NO_MATCH
#define STATUS_NO_MATCH ((NTSTATUS)0xC0000272L)
#endif

/* avl generic tables: the root hangs right of BalancedRoot, whose parent is itself and which ends every walk up. */

static PVOID node_data(PRTL_BALANCED_LINKS node)
{
    return node + 1;
}

static PRTL_BALANCED_LINKS leftmost(PRTL_BALANCED_LINKS node)
{
    while (node->LeftChild)
        node = node->LeftChild;
    return node;
}

static PRTL_BALANCED_LINKS rightmost(PRTL_BALANCED_LINKS node)
{
    while (node->RightChild)
        node = node->RightChild;
    return node;
}

static PRTL_BALANCED_LINKS real_successor(PRTL_BALANCED_LINKS node)
{
    if (node->RightChild)
        return leftmost(node->RightChild);
    PRTL_BALANCED_LINKS parent = node->Parent;
    while (parent->RightChild == node) {
        node = parent;
        parent = parent->Parent;
    }
    return parent->LeftChild == node ? parent : nullptr;
}

static PRTL_BALANCED_LINKS real_predecessor(PRTL_BALANCED_LINKS node)
{
    if (node->LeftChild)
        return rightmost(node->LeftChild);
    PRTL_BALANCED_LINKS parent = node->Parent;
    while (parent->LeftChild == node) {
        node = parent;
        parent = parent->Parent;
    }
    /* coming up the left edge ends on BalancedRoot, which is no element. */
    return parent->RightChild == node && parent->Parent != parent ? parent : nullptr;
}

static TABLE_SEARCH_RESULT find_node_or_parent(PRTL_AVL_TABLE table, PVOID buffer, PRTL_BALANCED_LINKS *found)
{
    if (!table->NumberGenericTableElements)
        return TableEmptyTree;
    PRTL_BALANCED_LINKS node = table->BalancedRoot.RightChild;
    for (;;) {
        RTL_GENERIC_COMPARE_RESULTS result = table->CompareRoutine(table, buffer, node_data(node));
        if (result == GenericLessThan) {
            if (!node->LeftChild) {
                *found = node;
                return TableInsertAsLeft;
            }
            node = node->LeftChild;
        } else if (result == GenericGreaterThan) {
            if (!node->RightChild) {
                *found = node;
                return TableInsertAsRight;
            }
            node = node->RightChild;
        } else {
            *found = node;
            return TableFoundNode;
        }
    }
}

/* moves node up over its parent. */
static void promote_node(PRTL_BALANCED_LINKS node)
{
    PRTL_BALANCED_LINKS parent = node->Parent, grand = parent->Parent;
    if (parent->LeftChild == node) {
        parent->LeftChild = node->RightChild;
        if (parent->LeftChild)
            parent->LeftChild->Parent = parent;
        node->RightChild = parent;
    } else {
        parent->RightChild = node->LeftChild;
        if (parent->RightChild)
            parent->RightChild->Parent = parent;
        node->LeftChild = parent;
    }
    parent->Parent = node;
    if (grand->LeftChild == parent)
        grand->LeftChild = node;
    else
        grand->RightChild = node;
    node->Parent = grand;
}

/* rotates a node twice as heavy on one side; TRUE when the height of the subtree did not change, which only a
 * delete sees. */
static BOOLEAN rebalance_node(PRTL_BALANCED_LINKS node)
{
    CHAR heavy = node->Balance;
    PRTL_BALANCED_LINKS child = heavy == 1 ? node->RightChild : node->LeftChild;
    if (child->Balance == heavy) {
        promote_node(child);
        child->Balance = 0;
        node->Balance = 0;
        return FALSE;
    }
    if (child->Balance == -heavy) {
        PRTL_BALANCED_LINKS grand = heavy == 1 ? child->LeftChild : child->RightChild;
        promote_node(grand);
        promote_node(grand);
        node->Balance = 0;
        child->Balance = 0;
        if (grand->Balance == heavy)
            node->Balance = -heavy;
        else if (grand->Balance == -heavy)
            child->Balance = heavy;
        grand->Balance = 0;
        return FALSE;
    }
    promote_node(child);
    child->Balance = -heavy;
    return TRUE;
}

void NTAPI RtlInitializeGenericTableAvl(PRTL_AVL_TABLE table, PRTL_AVL_COMPARE_ROUTINE compare,
                                        PRTL_AVL_ALLOCATE_ROUTINE allocate, PRTL_AVL_FREE_ROUTINE free_routine,
                                        PVOID context)
{
    memset(table, 0, sizeof(*table));
    table->CompareRoutine = compare;
    table->AllocateRoutine = allocate;
    table->FreeRoutine = free_routine;
    table->TableContext = context;
    table->BalancedRoot.Parent = &table->BalancedRoot;
}

/* BalancedRoot counts as heavy left while an insert climbs, so reaching it ends the walk and deepens the tree. */
PVOID NTAPI RtlInsertElementGenericTableFullAvl(PRTL_AVL_TABLE table, PVOID buffer, ULONG size, PBOOLEAN new_element,
                                                PVOID node_or_parent, TABLE_SEARCH_RESULT result)
{
    PRTL_BALANCED_LINKS node = node_or_parent;
    if (result != TableFoundNode) {
        ULONG total = size + sizeof(RTL_BALANCED_LINKS);
        PRTL_BALANCED_LINKS entry = total >= size ? table->AllocateRoutine(table, total) : nullptr;
        if (!entry) {
            if (new_element)
                *new_element = FALSE;
            return nullptr;
        }
        memset(entry, 0, sizeof(*entry));
        table->NumberGenericTableElements++;
        if (result == TableEmptyTree) {
            table->BalancedRoot.RightChild = entry;
            entry->Parent = &table->BalancedRoot;
            table->DepthOfTree = 1;
        } else {
            if (result == TableInsertAsLeft)
                node->LeftChild = entry;
            else
                node->RightChild = entry;
            entry->Parent = node;
            table->BalancedRoot.Balance = -1;
            PRTL_BALANCED_LINKS child = entry, parent = node;
            for (;;) {
                CHAR side = parent->LeftChild == child ? -1 : 1;
                if (parent->Balance) {
                    if (parent->Balance == side) {
                        rebalance_node(parent);
                    } else {
                        parent->Balance = 0;
                        if (!table->BalancedRoot.Balance)
                            table->DepthOfTree++;
                    }
                    break;
                }
                parent->Balance = side;
                child = parent;
                parent = parent->Parent;
            }
        }
        memmove(node_data(entry), buffer, size);
        node = entry;
    }
    if (new_element)
        *new_element = result != TableFoundNode;
    table->WhichOrderedElement = 0;
    table->OrderedPointer = nullptr;
    return node_data(node);
}

PVOID NTAPI RtlInsertElementGenericTableAvl(PRTL_AVL_TABLE table, PVOID buffer, ULONG size, PBOOLEAN new_element)
{
    PRTL_BALANCED_LINKS node = nullptr;
    TABLE_SEARCH_RESULT result = find_node_or_parent(table, buffer, &node);
    return RtlInsertElementGenericTableFullAvl(table, buffer, size, new_element, node, result);
}

/* a node with two children is replaced by its neighbour on its heavier side, which is unlinked in its stead. */
static void delete_node(PRTL_AVL_TABLE table, PRTL_BALANCED_LINKS node)
{
    if (node == table->RestartKey)
        table->RestartKey = real_predecessor(node);
    table->DeleteCount++;

    PRTL_BALANCED_LINKS gone = node;
    if (node->LeftChild && node->RightChild)
        gone = node->Balance < 0 ? rightmost(node->LeftChild) : leftmost(node->RightChild);
    PRTL_BALANCED_LINKS parent = gone->Parent;
    PRTL_BALANCED_LINKS child = gone->LeftChild ? gone->LeftChild : gone->RightChild;
    CHAR side = -1;
    if (parent->LeftChild == gone) {
        parent->LeftChild = child;
    } else {
        parent->RightChild = child;
        side = 1;
    }
    if (child)
        child->Parent = parent;

    /* BalancedRoot counts as balanced while a delete climbs, so reaching it shortens the tree. */
    table->BalancedRoot.Balance = 0;
    for (;;) {
        if (parent->Balance == side) {
            parent->Balance = 0;
        } else if (!parent->Balance) {
            parent->Balance = -side;
            if (table->BalancedRoot.Balance)
                table->DepthOfTree--;
            break;
        } else {
            if (rebalance_node(parent))
                break;
            parent = parent->Parent;
        }
        side = parent->Parent->RightChild == parent ? 1 : -1;
        parent = parent->Parent;
    }

    if (gone != node) {
        *gone = *node;
        if (node->Parent->LeftChild == node)
            gone->Parent->LeftChild = gone;
        else
            gone->Parent->RightChild = gone;
        if (gone->LeftChild)
            gone->LeftChild->Parent = gone;
        if (gone->RightChild)
            gone->RightChild->Parent = gone;
    }
    table->NumberGenericTableElements--;
    table->WhichOrderedElement = 0;
    table->OrderedPointer = nullptr;
    table->FreeRoutine(table, node);
}

BOOLEAN NTAPI RtlDeleteElementGenericTableAvl(PRTL_AVL_TABLE table, PVOID buffer)
{
    PRTL_BALANCED_LINKS node;
    if (find_node_or_parent(table, buffer, &node) != TableFoundNode)
        return FALSE;
    delete_node(table, node);
    return TRUE;
}

void NTAPI RtlDeleteElementGenericTableAvlEx(PRTL_AVL_TABLE table, PVOID node_or_parent)
{
    delete_node(table, node_or_parent);
}

PVOID NTAPI RtlLookupElementGenericTableAvl(PRTL_AVL_TABLE table, PVOID buffer)
{
    PRTL_BALANCED_LINKS node;
    if (find_node_or_parent(table, buffer, &node) != TableFoundNode)
        return nullptr;
    return node_data(node);
}

PVOID NTAPI RtlLookupElementGenericTableFullAvl(PRTL_AVL_TABLE table, PVOID buffer, PVOID *node_or_parent,
                                                TABLE_SEARCH_RESULT *search_result)
{
    PRTL_BALANCED_LINKS node;
    TABLE_SEARCH_RESULT result = find_node_or_parent(table, buffer, &node);
    *search_result = result;
    if (result == TableEmptyTree)
        return nullptr;
    *node_or_parent = node;
    return result == TableFoundNode ? node_data(node) : nullptr;
}

/* the restart key holds the element returned last; an enumeration that reaches the end leaves it there. */
PVOID NTAPI RtlEnumerateGenericTableAvl(PRTL_AVL_TABLE table, BOOLEAN restart)
{
    if (restart)
        table->RestartKey = nullptr;
    if (!table->NumberGenericTableElements)
        return nullptr;
    PRTL_BALANCED_LINKS node = table->RestartKey ? real_successor(table->RestartKey)
                                                 : leftmost(table->BalancedRoot.RightChild);
    if (!node)
        return nullptr;
    table->RestartKey = node;
    return node_data(node);
}

PVOID NTAPI RtlEnumerateGenericTableWithoutSplayingAvl(PRTL_AVL_TABLE table, PVOID *restart_key)
{
    if (!table->NumberGenericTableElements)
        return nullptr;
    PRTL_BALANCED_LINKS node = *restart_key ? real_successor(*restart_key) : leftmost(table->BalancedRoot.RightChild);
    if (!node)
        return nullptr;
    *restart_key = node;
    return node_data(node);
}

/* the first of the elements equal to buffer, its node left in the restart key for enumerating the others. */
PVOID NTAPI RtlLookupFirstMatchingElementGenericTableAvl(PRTL_AVL_TABLE table, PVOID buffer, PVOID *restart_key)
{
    PRTL_BALANCED_LINKS node, previous;
    *restart_key = nullptr;
    if (find_node_or_parent(table, buffer, &node) != TableFoundNode)
        return nullptr;
    while ((previous = real_predecessor(node)) &&
           table->CompareRoutine(table, buffer, node_data(previous)) == GenericEqual)
        node = previous;
    *restart_key = node;
    return node_data(node);
}

/*
 * enumerates from the restart key while the delete count says no element went away since, else from where buffer
 * would sit. elements the match function answers STATUS_NO_MATCH for are skipped; any other status but success
 * ends the enumeration with nullptr, the restart key on that element.
 */
PVOID NTAPI RtlEnumerateGenericTableLikeADirectory(PRTL_AVL_TABLE table, PRTL_AVL_MATCH_FUNCTION match,
                                                   PVOID match_data, ULONG next_flag, PVOID *restart_key,
                                                   PULONG delete_count, PVOID buffer)
{
    if (!table->NumberGenericTableElements) {
        *restart_key = nullptr;
        return nullptr;
    }
    PRTL_BALANCED_LINKS node = *restart_key;
    if (*delete_count != table->DeleteCount)
        node = nullptr;
    if (!node) {
        PRTL_BALANCED_LINKS found = nullptr;
        TABLE_SEARCH_RESULT result = find_node_or_parent(table, buffer, &found);
        if (result == TableInsertAsRight) {
            node = real_successor(found);
            next_flag = FALSE;
        } else if (result == TableFoundNode) {
            node = found;
        } else {
            node = found;
            next_flag = FALSE;
        }
    }
    if (next_flag && node)
        node = real_successor(node);
    NTSTATUS status;
    for (;;) {
        if (!node)
            return nullptr;
        status = match(table, node_data(node), match_data);
        if (status != STATUS_NO_MATCH)
            break;
        node = real_successor(node);
    }
    *restart_key = node;
    *delete_count = table->DeleteCount;
    return status == STATUS_SUCCESS ? node_data(node) : nullptr;
}

/* elements by key order, walked from the cached position, the first or the last, whichever is nearest. */
PVOID NTAPI RtlGetElementGenericTableAvl(PRTL_AVL_TABLE table, ULONG index)
{
    ULONG count = table->NumberGenericTableElements, which = table->WhichOrderedElement;
    if (index == ~0u || index + 1 > count)
        return nullptr;
    PRTL_BALANCED_LINKS node = table->OrderedPointer;
    if (!node) {
        node = leftmost(table->BalancedRoot.RightChild);
        which = 0;
        table->OrderedPointer = node;
        table->WhichOrderedElement = 0;
    }
    if (index != which) {
        if (index >= which) {
            ULONG left = count - index;
            if (index - which > left) {
                node = rightmost(table->BalancedRoot.RightChild);
                for (; left != 1; left--)
                    node = real_predecessor(node);
            } else {
                for (ULONG steps = index - which; steps; steps--)
                    node = real_successor(node);
            }
        } else if (index < which / 2) {
            node = leftmost(table->BalancedRoot.RightChild);
            for (ULONG steps = index; steps; steps--)
                node = real_successor(node);
        } else {
            for (ULONG steps = which - index; steps; steps--)
                node = real_predecessor(node);
        }
        table->OrderedPointer = node;
        table->WhichOrderedElement = index;
    }
    return node_data(node);
}

ULONG NTAPI RtlNumberGenericTableElementsAvl(PRTL_AVL_TABLE table)
{
    return table->NumberGenericTableElements;
}

BOOLEAN NTAPI RtlIsGenericTableEmptyAvl(PRTL_AVL_TABLE table)
{
    return table->NumberGenericTableElements == 0;
}
