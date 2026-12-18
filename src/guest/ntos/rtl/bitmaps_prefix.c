#include "../ntos.h"

/*
 * a prefix table chains one splay tree per count of name components, longest first, back to the table itself, whose
 * count of 0 ends every walk. names differing only in case hang in a ring off the tree node of the first one.
 */
#define NTC_TABLE 0x800
#define NTC_ROOT 0x801
#define NTC_INTERNAL 0x802
#define NTC_CASE_MATCH 0x803

enum { IS_LESS, IS_PREFIX, IS_EQUAL, IS_GREATER };

PRTL_SPLAY_LINKS NTAPI RtlSplay(PRTL_SPLAY_LINKS links);
PRTL_SPLAY_LINKS NTAPI RtlDelete(PRTL_SPLAY_LINKS links);
PRTL_SPLAY_LINKS NTAPI RtlRealSuccessor(PRTL_SPLAY_LINKS links);

#define ENTRY_OF(links) CONTAINING_RECORD(links, UNICODE_PREFIX_TABLE_ENTRY, Links)

static WCHAR upcase(WCHAR c)
{
    if (c < 'a')
        return c;
    if (c <= 'z')
        return c - 32;
    return c < 0xC0 ? c : RtlUpcaseUnicodeChar(c);
}

/* one more than the backslashes before the last character. */
static CSHORT name_length(PCUNICODE_STRING name)
{
    ULONG count = name->Length / sizeof(WCHAR);
    CSHORT n = 1;
    for (ULONG i = 0; i + 1 < count; i++)
        n += name->Buffer[i] == L'\\';
    return n;
}

/*
 * where prefix sorts against name: the first exact characters match exactly, the rest ignoring case. a backslash
 * sorts below any character, and a prefix followed by a backslash in name is a prefix of it.
 */
static ULONG compare_names(PCUNICODE_STRING prefix, PCUNICODE_STRING name, ULONG exact)
{
    ULONG plen = prefix->Length / sizeof(WCHAR), nlen = name->Length / sizeof(WCHAR);
    if (plen == 1 && prefix->Buffer[0] == L'\\' && nlen > 1 && name->Buffer[0] == L'\\')
        return IS_PREFIX;
    ULONG max = plen < nlen ? plen : nlen, i = 0;
    WCHAR a = 0, b = 0;
    if (exact > max)
        exact = max;
    for (; i < exact; i++) {
        a = prefix->Buffer[i];
        b = name->Buffer[i];
        if (a != b)
            break;
    }
    if (i == exact) {
        for (; i < max; i++) {
            a = prefix->Buffer[i];
            b = name->Buffer[i];
            if (a != b && (a = upcase(a)) != (b = upcase(b)))
                break;
        }
    }
    if (i < max) {
        if (a == L'\\')
            return IS_LESS;
        if (b == L'\\')
            return IS_GREATER;
        return a < b ? IS_LESS : IS_GREATER;
    }
    if (plen < nlen)
        return name->Buffer[plen] == L'\\' ? IS_PREFIX : IS_LESS;
    return plen > nlen ? IS_GREATER : IS_EQUAL;
}

/* splays node to the root of tree, which prev chains to. */
static PUNICODE_PREFIX_TABLE_ENTRY splay_tree(PUNICODE_PREFIX_TABLE_ENTRY prev, PUNICODE_PREFIX_TABLE_ENTRY tree,
                                              PUNICODE_PREFIX_TABLE_ENTRY node)
{
    PUNICODE_PREFIX_TABLE_ENTRY next = tree->NextPrefixTree;
    tree->NextPrefixTree = nullptr;
    tree->NodeTypeCode = NTC_INTERNAL;
    PUNICODE_PREFIX_TABLE_ENTRY root = ENTRY_OF(RtlSplay(&node->Links));
    root->NodeTypeCode = NTC_ROOT;
    prev->NextPrefixTree = root;
    root->NextPrefixTree = next;
    return root;
}

/* the tree in the chain before tree, the chain running round through the table. */
static PUNICODE_PREFIX_TABLE_ENTRY previous_tree(PUNICODE_PREFIX_TABLE_ENTRY tree)
{
    PUNICODE_PREFIX_TABLE_ENTRY prev = tree->NextPrefixTree;
    while (prev->NextPrefixTree != tree)
        prev = prev->NextPrefixTree;
    return prev;
}

static PRTL_SPLAY_LINKS leftmost(PRTL_SPLAY_LINKS links)
{
    while (links->LeftChild)
        links = links->LeftChild;
    return links;
}

void NTAPI RtlInitializeUnicodePrefix(PUNICODE_PREFIX_TABLE table)
{
    table->NodeTypeCode = NTC_TABLE;
    table->NameLength = 0;
    table->NextPrefixTree = (PUNICODE_PREFIX_TABLE_ENTRY)table;
    table->LastNextEntry = nullptr;
}

/* false when the very same name, case included, is in the table already. */
BOOLEAN NTAPI RtlInsertUnicodePrefix(PUNICODE_PREFIX_TABLE table, PUNICODE_STRING prefix,
                                     PUNICODE_PREFIX_TABLE_ENTRY entry)
{
    CSHORT length = name_length(prefix);
    entry->NameLength = length;
    entry->Prefix = prefix;
    entry->Links.Parent = &entry->Links;
    entry->Links.LeftChild = nullptr;
    entry->Links.RightChild = nullptr;
    PUNICODE_PREFIX_TABLE_ENTRY prev = (PUNICODE_PREFIX_TABLE_ENTRY)table, tree = table->NextPrefixTree;
    while (tree->NameLength > length) {
        prev = tree;
        tree = tree->NextPrefixTree;
    }
    if (tree->NameLength != length) {
        prev->NextPrefixTree = entry;
        entry->NextPrefixTree = tree;
        entry->NodeTypeCode = NTC_ROOT;
        entry->CaseMatch = entry;
        return TRUE;
    }
    PUNICODE_PREFIX_TABLE_ENTRY node = tree;
    for (;;) {
        ULONG cmp = compare_names(node->Prefix, prefix, 0);
        if (cmp == IS_EQUAL)
            break;
        PRTL_SPLAY_LINKS *child = cmp == IS_GREATER ? &node->Links.LeftChild : &node->Links.RightChild;
        if (!*child) {
            entry->NextPrefixTree = nullptr;
            entry->NodeTypeCode = NTC_INTERNAL;
            entry->CaseMatch = entry;
            *child = &entry->Links;
            entry->Links.Parent = &node->Links;
            splay_tree(prev, tree, node);
            return TRUE;
        }
        node = ENTRY_OF(*child);
    }
    PUNICODE_PREFIX_TABLE_ENTRY e = node;
    do {
        if (compare_names(e->Prefix, prefix, ~0u) == IS_EQUAL)
            return FALSE;
        e = e->CaseMatch;
    } while (e != node);
    entry->NextPrefixTree = nullptr;
    entry->NodeTypeCode = NTC_CASE_MATCH;
    entry->CaseMatch = node->CaseMatch;
    node->CaseMatch = entry;
    splay_tree(prev, tree, node);
    return TRUE;
}

/*
 * the longest prefix of name in the table. with a case index, the first characters up to it must match exactly and
 * the whole case ring of the node is tried; without, the node found is splayed to the root of its tree.
 */
PUNICODE_PREFIX_TABLE_ENTRY NTAPI RtlFindUnicodePrefix(PUNICODE_PREFIX_TABLE table, PCUNICODE_STRING name,
                                                       ULONG case_index)
{
    CSHORT length = name_length(name);
    PUNICODE_PREFIX_TABLE_ENTRY prev = (PUNICODE_PREFIX_TABLE_ENTRY)table, tree = table->NextPrefixTree;
    while (tree->NameLength > length) {
        prev = tree;
        tree = tree->NextPrefixTree;
    }
    for (; tree->NameLength > 0; prev = tree, tree = tree->NextPrefixTree) {
        PRTL_SPLAY_LINKS links = &tree->Links;
        while (links) {
            PUNICODE_PREFIX_TABLE_ENTRY node = ENTRY_OF(links);
            ULONG cmp = compare_names(node->Prefix, name, 0);
            if (cmp == IS_LESS) {
                links = links->RightChild;
                continue;
            }
            if (cmp == IS_GREATER) {
                links = links->LeftChild;
                continue;
            }
            if (case_index) {
                PUNICODE_PREFIX_TABLE_ENTRY e = node;
                do {
                    cmp = compare_names(e->Prefix, name, case_index);
                    if (cmp == IS_PREFIX || cmp == IS_EQUAL)
                        return e;
                    e = e->CaseMatch;
                } while (e != node);
                break;
            }
            if (node->NodeTypeCode == NTC_INTERNAL)
                node = splay_tree(prev, tree, node);
            return node;
        }
    }
    return nullptr;
}

void NTAPI RtlRemoveUnicodePrefix(PUNICODE_PREFIX_TABLE table, PUNICODE_PREFIX_TABLE_ENTRY entry)
{
    table->LastNextEntry = nullptr;
    if (entry->NodeTypeCode == NTC_CASE_MATCH) {
        PUNICODE_PREFIX_TABLE_ENTRY prev = entry->CaseMatch;
        while (prev->CaseMatch != entry)
            prev = prev->CaseMatch;
        prev->CaseMatch = entry->CaseMatch;
        return;
    }
    if (entry->NodeTypeCode != NTC_ROOT && entry->NodeTypeCode != NTC_INTERNAL)
        return;
    if (entry->CaseMatch == entry) {
        PRTL_SPLAY_LINKS root = &entry->Links;
        while (root->Parent != root)
            root = root->Parent;
        PUNICODE_PREFIX_TABLE_ENTRY tree = ENTRY_OF(root);
        PRTL_SPLAY_LINKS left = RtlDelete(&entry->Links);
        if (!left) {
            previous_tree(tree)->NextPrefixTree = tree->NextPrefixTree;
        } else if (left != root) {
            PUNICODE_PREFIX_TABLE_ENTRY now = ENTRY_OF(left);
            now->NodeTypeCode = NTC_ROOT;
            previous_tree(tree)->NextPrefixTree = now;
            now->NextPrefixTree = tree->NextPrefixTree;
            tree->NextPrefixTree = nullptr;
            tree->NodeTypeCode = NTC_INTERNAL;
        }
        return;
    }
    /* a case match takes the place of the entry in the tree. */
    PUNICODE_PREFIX_TABLE_ENTRY heir = entry->CaseMatch;
    while (heir->CaseMatch != entry)
        heir = heir->CaseMatch;
    heir->CaseMatch = entry->CaseMatch;
    heir->NodeTypeCode = entry->NodeTypeCode;
    heir->NextPrefixTree = entry->NextPrefixTree;
    heir->Links = entry->Links;
    PRTL_SPLAY_LINKS parent = entry->Links.Parent;
    if (parent == &entry->Links) {
        heir->Links.Parent = &heir->Links;
        previous_tree(entry)->NextPrefixTree = heir;
    } else if (parent->LeftChild == &entry->Links) {
        parent->LeftChild = &heir->Links;
    } else {
        parent->RightChild = &heir->Links;
    }
    if (heir->Links.LeftChild)
        heir->Links.LeftChild->Parent = &heir->Links;
    if (heir->Links.RightChild)
        heir->Links.RightChild->Parent = &heir->Links;
}

/* every entry once, tree by tree, each node followed by its case matches. */
PUNICODE_PREFIX_TABLE_ENTRY NTAPI RtlNextUnicodePrefix(PUNICODE_PREFIX_TABLE table, BOOLEAN restart)
{
    PUNICODE_PREFIX_TABLE_ENTRY last = table->LastNextEntry, next;
    if (restart || !last) {
        PUNICODE_PREFIX_TABLE_ENTRY tree = table->NextPrefixTree;
        if (tree->NodeTypeCode == NTC_TABLE)
            return nullptr;
        next = ENTRY_OF(leftmost(&tree->Links));
    } else {
        next = last->CaseMatch;
        if (next->NodeTypeCode != NTC_CASE_MATCH) {
            PRTL_SPLAY_LINKS links = RtlRealSuccessor(&next->Links);
            if (links) {
                next = ENTRY_OF(links);
            } else {
                /* windows climbs from the last entry, which faults when it is a case match. */
                links = &next->Links;
                while (links->Parent != links)
                    links = links->Parent;
                PUNICODE_PREFIX_TABLE_ENTRY tree = ENTRY_OF(links)->NextPrefixTree;
                if (tree->NameLength <= 0)
                    return nullptr;
                next = ENTRY_OF(leftmost(&tree->Links));
            }
        }
    }
    table->LastNextEntry = next;
    return next;
}

#define PFX_NTC_TABLE 0x200
#define PFX_NTC_ROOT 0x201
#define PFX_NTC_INTERNAL 0x202

typedef struct _PREFIX_TABLE_ENTRY {
  CSHORT NodeTypeCode;
  CSHORT NameLength;
  struct _PREFIX_TABLE_ENTRY *NextPrefixTree;
  RTL_SPLAY_LINKS Links;
  PSTRING Prefix;
} PREFIX_TABLE_ENTRY, *PPREFIX_TABLE_ENTRY;

typedef struct _PREFIX_TABLE {
  CSHORT NodeTypeCode;
  CSHORT NameLength;
  PPREFIX_TABLE_ENTRY NextPrefixTree;
} PREFIX_TABLE, *PPREFIX_TABLE;

MIME_FIELD_AT(PREFIX_TABLE_ENTRY, Links, 0x10);
MIME_FIELD_AT(PREFIX_TABLE_ENTRY, Prefix, 0x28);
MIME_STATIC_ASSERT(sizeof(PREFIX_TABLE_ENTRY) == 0x30, "PREFIX_TABLE_ENTRY");
MIME_STATIC_ASSERT(sizeof(PREFIX_TABLE) == 0x10, "PREFIX_TABLE");

#define PFX_ENTRY_OF(links) CONTAINING_RECORD(links, PREFIX_TABLE_ENTRY, Links)

static CSHORT pfx_name_length(const STRING *name)
{
  ULONG count = name->Length;
  CSHORT n = 1;

  for (ULONG i = 0; i + 1 < count; i++) {
    if (name->Buffer[i] == '\\') {
      n++;
    }
  }
  return n;
}

static ULONG pfx_compare_names(const STRING *prefix, const STRING *name)
{
  ULONG plen = prefix->Length;
  ULONG nlen = name->Length;

  if (plen == 1 && prefix->Buffer[0] == '\\' && nlen > 1 &&
      name->Buffer[0] == '\\') {
    return IS_PREFIX;
  }

  ULONG max = plen < nlen ? plen : nlen;
  ULONG i = 0;
  UCHAR a = 0;
  UCHAR b = 0;

  for (; i < max; i++) {
    a = (UCHAR)prefix->Buffer[i];
    b = (UCHAR)name->Buffer[i];
    if (a != b) {
      break;
    }
  }

  if (i < max) {
    if (a == '\\') {
      return IS_LESS;
    }
    if (b == '\\') {
      return IS_GREATER;
    }
    return a < b ? IS_LESS : IS_GREATER;
  }

  if (plen < nlen) {
    return name->Buffer[plen] == '\\' ? IS_PREFIX : IS_LESS;
  }
  return plen > nlen ? IS_GREATER : IS_EQUAL;
}

static PPREFIX_TABLE_ENTRY pfx_splay_tree(PPREFIX_TABLE_ENTRY prev,
                                          PPREFIX_TABLE_ENTRY tree,
                                          PPREFIX_TABLE_ENTRY node)
{
  PPREFIX_TABLE_ENTRY next = tree->NextPrefixTree;

  tree->NextPrefixTree = nullptr;
  tree->NodeTypeCode = PFX_NTC_INTERNAL;
  PPREFIX_TABLE_ENTRY root = PFX_ENTRY_OF(RtlSplay(&node->Links));
  root->NodeTypeCode = PFX_NTC_ROOT;
  prev->NextPrefixTree = root;
  root->NextPrefixTree = next;
  return root;
}

static PPREFIX_TABLE_ENTRY pfx_previous_tree(PPREFIX_TABLE_ENTRY tree)
{
  PPREFIX_TABLE_ENTRY prev = tree->NextPrefixTree;

  while (prev->NextPrefixTree != tree) {
    prev = prev->NextPrefixTree;
  }
  return prev;
}

void NTAPI PfxInitialize(PPREFIX_TABLE table)
{
  table->NodeTypeCode = PFX_NTC_TABLE;
  table->NameLength = 0;
  table->NextPrefixTree = (PPREFIX_TABLE_ENTRY)table;
}

BOOLEAN NTAPI PfxInsertPrefix(PPREFIX_TABLE table, PSTRING prefix,
                              PPREFIX_TABLE_ENTRY entry)
{
  CSHORT length = pfx_name_length(prefix);

  entry->NameLength = length;
  entry->Prefix = prefix;
  entry->Links.Parent = &entry->Links;
  entry->Links.LeftChild = nullptr;
  entry->Links.RightChild = nullptr;

  PPREFIX_TABLE_ENTRY prev = (PPREFIX_TABLE_ENTRY)table;
  PPREFIX_TABLE_ENTRY tree = table->NextPrefixTree;

  while (tree->NameLength > length) {
    prev = tree;
    tree = tree->NextPrefixTree;
  }

  if (tree->NameLength != length) {
    prev->NextPrefixTree = entry;
    entry->NextPrefixTree = tree;
    entry->NodeTypeCode = PFX_NTC_ROOT;
    return TRUE;
  }

  PPREFIX_TABLE_ENTRY node = tree;
  for (;;) {
    ULONG cmp = pfx_compare_names(node->Prefix, prefix);
    if (cmp == IS_EQUAL) {
      return FALSE;
    }

    PRTL_SPLAY_LINKS *child =
        cmp == IS_GREATER ? &node->Links.LeftChild : &node->Links.RightChild;
    if (!*child) {
      entry->NextPrefixTree = nullptr;
      entry->NodeTypeCode = PFX_NTC_INTERNAL;
      *child = &entry->Links;
      entry->Links.Parent = &node->Links;
      pfx_splay_tree(prev, tree, node);
      return TRUE;
    }
    node = PFX_ENTRY_OF(*child);
  }
}

void NTAPI PfxRemovePrefix(PPREFIX_TABLE table, PPREFIX_TABLE_ENTRY entry)
{
  (void)table;
  if (entry->NodeTypeCode != PFX_NTC_ROOT &&
      entry->NodeTypeCode != PFX_NTC_INTERNAL) {
    return;
  }

  PRTL_SPLAY_LINKS root = &entry->Links;
  while (root->Parent != root) {
    root = root->Parent;
  }

  PPREFIX_TABLE_ENTRY tree = PFX_ENTRY_OF(root);
  PRTL_SPLAY_LINKS left = RtlDelete(&entry->Links);

  if (!left) {
    pfx_previous_tree(tree)->NextPrefixTree = tree->NextPrefixTree;
  }
  else if (left != root) {
    PPREFIX_TABLE_ENTRY now = PFX_ENTRY_OF(left);
    now->NodeTypeCode = PFX_NTC_ROOT;
    pfx_previous_tree(tree)->NextPrefixTree = now;
    now->NextPrefixTree = tree->NextPrefixTree;
    tree->NextPrefixTree = nullptr;
    tree->NodeTypeCode = PFX_NTC_INTERNAL;
  }
}

PPREFIX_TABLE_ENTRY NTAPI PfxFindPrefix(PPREFIX_TABLE table, PSTRING full_name)
{
  CSHORT length = pfx_name_length(full_name);
  PPREFIX_TABLE_ENTRY prev = (PPREFIX_TABLE_ENTRY)table;
  PPREFIX_TABLE_ENTRY tree = table->NextPrefixTree;

  while (tree->NameLength > length) {
    prev = tree;
    tree = tree->NextPrefixTree;
  }

  for (; tree->NameLength > 0; prev = tree, tree = tree->NextPrefixTree) {
    PRTL_SPLAY_LINKS links = &tree->Links;
    while (links) {
      PPREFIX_TABLE_ENTRY node = PFX_ENTRY_OF(links);
      ULONG cmp = pfx_compare_names(node->Prefix, full_name);
      if (cmp == IS_LESS) {
        links = links->RightChild;
        continue;
      }
      if (cmp == IS_GREATER) {
        links = links->LeftChild;
        continue;
      }
      if (node->NodeTypeCode == PFX_NTC_INTERNAL) {
        node = pfx_splay_tree(prev, tree, node);
      }
      return node;
    }
  }

  return nullptr;
}
