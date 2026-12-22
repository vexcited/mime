#include "spvbuild.h"

#include "GLSL.std.450.h"

#define NONE 0xFFFFFFFFu
#define MAX_SLOTS 65536u
#define MAX_LANES 8u

enum { F32, U32, I32, LOGIC, KINDS, OTHER = KINDS };

/* what an id of the module stands for. */
enum {
  NAME_FREE,
  NAME_KEPT,
  NAME_TYPE,
  NAME_CONSTANT,
  NAME_GLOBAL,
  NAME_LANES,
  NAME_WHOLE,
  NAME_SLOT,
};

typedef struct Name {
  uint8_t what, kind, count, members;
  uint32_t x, type;
} Name;

/* a scalar. constants have no instruction. */
typedef struct Value {
  uint32_t alias, ins, bits;
  uint8_t lane, kind, nonuniform, need;
  uint32_t id[KINDS];
} Value;

enum { ARG_LITERAL, ARG_ID, ARG_WHOLE, ARG_VALUE, ARG_VECTOR, ARG_NONE };

typedef struct Arg {
  uint8_t tag, kind, count;
  uint32_t x;
} Arg;

enum {
  INS_LIVE = 1,
  INS_ROOT = 2,
  INS_PRECISE = 4,
  INS_NONUNIFORM = 8,
  INS_PAIR = 16,
  INS_SLOT = 32,
  INS_LANEWISE = 64,
};

typedef struct Ins {
  uint16_t op;
  uint8_t lanes, flags;
  uint32_t sub, type, id, value;
  uint32_t args, count;
  uint32_t chain, hash;
} Ins;

typedef struct Block {
  uint32_t label, first, end;
  uint32_t merge, cont, loop;
  uint32_t succ, succ_count, pred, pred_count;
  uint32_t idom, order, child, sibling, frontier, phis;
  uint32_t ins, ins_end;
  uint8_t reached, kept;
} Block;

typedef struct Phi {
  uint32_t ins, slot, next;
  /* the instruction it was read from, and the lane it has. */
  uint32_t from, lane;
} Phi;

typedef struct Variable {
  uint32_t id, slot, size, user;
  uint8_t kind, out, shared;
} Variable;

typedef struct Function {
  uint32_t at, id, end, calls, returns, last_return;
  uint8_t inlined;
  uint32_t code, code_count;
} Function;

typedef struct Link {
  uint32_t x, next;
} Link;

typedef struct Chunk {
  struct Chunk *next;
  size_t used, size;
} Chunk;

#define LIST(T) \
  struct { \
    T *at; \
    uint32_t count, capacity; \
  }

typedef struct Optimizer {
  SpvBuilder *b;
  const MimeAllocator *alloc;
  Chunk *chunks;
  int failed;
  const uint32_t *words;
  uint32_t word_count, bound, fresh, main;

  Name *names;
  uint8_t *marks;
  uint32_t *block_of, *parent_of;
  uint32_t *slot_variable;
  uint32_t slot_count;

  LIST(Function) functions;
  LIST(Variable) variables;
  LIST(uint32_t) code;
  LIST(Value) values;
  LIST(Ins) ins;
  LIST(Arg) args;
  LIST(uint32_t) refs;
  LIST(uint32_t) uses;
  LIST(Link) decorated;

  /* of the function being read. */
  uint32_t function;
  LIST(Block) blocks;
  LIST(uint32_t) links;
  LIST(uint32_t) order;
  LIST(Link) lists;
  LIST(Phi) phis;
  LIST(uint32_t) work;
  LIST(Link) undo;
  LIST(uint32_t) log;
  uint32_t *current, *stored;
  uint32_t block;
  uint32_t zero;
  uint32_t table[1024];
} Optimizer;

/* ------------------------------------------------------------------ memory */

static void *grab(Optimizer *o, size_t size)
{
  size = (size + 15) & ~(size_t)15;
  Chunk *c = o->chunks;
  if (!c || c->size - c->used < size) {
    size_t room = size > 65536 ? size : 65536;
    c = mime_alloc(o->alloc, sizeof(Chunk) + 16 + room);
    if (!c) {
      o->failed = 1;
      return nullptr;
    }
    c->next = o->chunks;
    c->size = room;
    c->used = 0;
    o->chunks = c;
  }
  void *p = (uint8_t *)(((uintptr_t)(c + 1) + 15) & ~(uintptr_t)15) + c->used;
  c->used += size;
  __builtin_memset(p, 0, size);
  return p;
}

/* after a failure the first element is written over until the pass gives up. */
static uint32_t extend(Optimizer *o, void *list, size_t size)
{
  struct Any {
    void *at;
    uint32_t count, capacity;
  } *l = list;
  if (l->count == l->capacity) {
    uint32_t capacity = l->capacity ? l->capacity * 2 : 256;
    void *at = grab(o, capacity * size);
    if (!at) {
      l->count = 1;
      return 0;
    }
    if (l->count)
      __builtin_memcpy(at, l->at, l->count * size);
    l->at = at;
    l->capacity = capacity;
  }
  return l->count++;
}

#define PUSH(o, list, ...) \
  do { \
    uint32_t pushed = extend((o), &(o)->list, sizeof(*(o)->list.at)); \
    (o)->list.at[pushed] = (__VA_ARGS__); \
  } while (0)

/* room for n elements in a row. */
static uint32_t extend_by(Optimizer *o, void *list, size_t size, uint32_t n)
{
  struct Any {
    void *at;
    uint32_t count, capacity;
  } *l = list;
  if (l->capacity - l->count < n) {
    uint32_t capacity = l->capacity ? l->capacity * 2 : 256;
    while (capacity - l->count < n)
      capacity *= 2;
    void *at = grab(o, capacity * size);
    if (!at) {
      l->count = n < l->capacity ? n : 0;
      return 0;
    }
    if (l->count)
      __builtin_memcpy(at, l->at, l->count * size);
    l->at = at;
    l->capacity = capacity;
  }
  uint32_t first = l->count;
  l->count += n;
  return first;
}

/* ------------------------------------------------------------------ opcodes */

static int is_terminator(uint32_t op)
{
  return op == SpvOpBranch || op == SpvOpBranchConditional ||
    op == SpvOpSwitch || op == SpvOpReturn || op == SpvOpUnreachable ||
    op == SpvOpKill || op == SpvOpReturnValue ||
    op == SpvOpTerminateInvocation;
}

static int has_result(uint32_t op)
{
  switch (op) {
    case SpvOpStore:
    case SpvOpImageWrite:
    case SpvOpControlBarrier:
    case SpvOpMemoryBarrier:
    case SpvOpEmitVertex:
    case SpvOpEndPrimitive:
    case SpvOpEmitStreamVertex:
    case SpvOpEndStreamPrimitive:
    case SpvOpDemoteToHelperInvocation:
    case SpvOpSelectionMerge:
    case SpvOpLoopMerge:
      return 0;
    default:
      return !is_terminator(op);
  }
}

/* where an image instruction has its mask of optional operands. */
static uint32_t image_mask(uint32_t op)
{
  switch (op) {
    case SpvOpImageSampleImplicitLod:
    case SpvOpImageSampleExplicitLod:
    case SpvOpImageFetch:
    case SpvOpImageRead:
    case SpvOpImageSparseSampleImplicitLod:
    case SpvOpImageSparseSampleExplicitLod:
    case SpvOpImageSparseFetch:
    case SpvOpImageSparseRead:
      return 2;
    case SpvOpImageSampleDrefImplicitLod:
    case SpvOpImageSampleDrefExplicitLod:
    case SpvOpImageGather:
    case SpvOpImageDrefGather:
    case SpvOpImageWrite:
    case SpvOpImageSparseSampleDrefImplicitLod:
    case SpvOpImageSparseSampleDrefExplicitLod:
    case SpvOpImageSparseGather:
    case SpvOpImageSparseDrefGather:
      return 3;
    default:
      return NONE;
  }
}

/* whether operand k, after any result, is a number and not an id. */
static int is_literal(uint32_t op, uint32_t k)
{
  switch (op) {
    case SpvOpLoad:
    case SpvOpCompositeExtract:
      return k >= 1;
    case SpvOpStore:
    case SpvOpCompositeInsert:
    case SpvOpVectorShuffle:
      return k >= 2;
    case SpvOpExtInst:
    case SpvOpArrayLength:
      return k == 1;
    case SpvOpBranch:
    case SpvOpSelectionMerge:
    case SpvOpLoopMerge:
      return 1;
    case SpvOpBranchConditional:
    case SpvOpSwitch:
      return k >= 1;
    case SpvOpRawAccessChainNV:
      return k == 4;
    default:
      return image_mask(op) == k;
  }
}

/* instructions the pass leaves alone but understands. */
static int is_known(uint32_t op)
{
  if (image_mask(op) != NONE || is_terminator(op) || !has_result(op))
    return 1;
  if (op >= SpvOpAtomicExchange && op <= SpvOpAtomicXor)
    return 1;
  switch (op) {
    case SpvOpExtInst:
    case SpvOpFunctionCall:
    case SpvOpImageTexelPointer:
    case SpvOpLoad:
    case SpvOpAccessChain:
    case SpvOpRawAccessChainNV:
    case SpvOpArrayLength:
    case SpvOpVectorShuffle:
    case SpvOpCompositeConstruct:
    case SpvOpCompositeExtract:
    case SpvOpCompositeInsert:
    case SpvOpSampledImage:
    case SpvOpImageQuerySizeLod:
    case SpvOpImageQuerySize:
    case SpvOpImageQueryLod:
    case SpvOpImageQueryLevels:
    case SpvOpImageQuerySamples:
    case SpvOpImageSparseTexelsResident:
    case SpvOpFConvert:
    case SpvOpBitcast:
    case SpvOpDot:
    case SpvOpPhi:
    case SpvOpLabel:
      return 1;
    default:
      return 0;
  }
}

/* works on each component alone. */
static int is_lanewise(uint32_t op)
{
  return (op >= SpvOpConvertFToU && op <= SpvOpConvertUToF) ||
    (op >= SpvOpSNegate && op <= SpvOpFMod) ||
    (op >= SpvOpIAddCarry && op <= SpvOpSMulExtended) ||
    op == SpvOpIsNan || op == SpvOpIsInf ||
    (op >= SpvOpLogicalEqual && op <= SpvOpFUnordGreaterThanEqual) ||
    (op >= SpvOpShiftRightLogical && op <= SpvOpBitCount) ||
    (op >= SpvOpDPdx && op <= SpvOpFwidthCoarse);
}

static int is_lanewise_glsl(uint32_t instruction)
{
  switch (instruction) {
    case GLSLstd450RoundEven:
    case GLSLstd450Trunc:
    case GLSLstd450FAbs:
    case GLSLstd450SAbs:
    case GLSLstd450Floor:
    case GLSLstd450Ceil:
    case GLSLstd450Fract:
    case GLSLstd450Sin:
    case GLSLstd450Cos:
    case GLSLstd450Exp2:
    case GLSLstd450Log2:
    case GLSLstd450Sqrt:
    case GLSLstd450InverseSqrt:
    case GLSLstd450UMin:
    case GLSLstd450SMin:
    case GLSLstd450UMax:
    case GLSLstd450SMax:
    case GLSLstd450Fma:
    case GLSLstd450FindILsb:
    case GLSLstd450FindSMsb:
    case GLSLstd450FindUMsb:
    case GLSLstd450NMin:
    case GLSLstd450NMax:
    case GLSLstd450NClamp:
      return 1;
    default:
      return 0;
  }
}

/* gives the same bits whether its operands are signed or not. */
static int ignores_sign(uint32_t op)
{
  switch (op) {
    case SpvOpIAdd:
    case SpvOpISub:
    case SpvOpIMul:
    case SpvOpIEqual:
    case SpvOpINotEqual:
    case SpvOpShiftRightLogical:
    case SpvOpShiftLeftLogical:
    case SpvOpBitwiseOr:
    case SpvOpBitwiseXor:
    case SpvOpBitwiseAnd:
    case SpvOpNot:
    case SpvOpBitReverse:
    case SpvOpBitCount:
      return 1;
    default:
      return 0;
  }
}

/* gives the same result wherever it runs with the same operands. */
static int is_pure(uint32_t op)
{
  switch (op) {
    case SpvOpAccessChain:
    case SpvOpRawAccessChainNV:
    case SpvOpArrayLength:
    case SpvOpExtInst:
    case SpvOpDot:
    case SpvOpBitcast:
    case SpvOpFConvert:
    case SpvOpCompositeConstruct:
    case SpvOpCompositeExtract:
    case SpvOpCompositeInsert:
    case SpvOpImageQuerySizeLod:
    case SpvOpImageQuerySize:
    case SpvOpImageQueryLevels:
    case SpvOpImageQuerySamples:
    case SpvOpImageTexelPointer:
      return 1;
    default:
      return is_lanewise(op) && !(op >= SpvOpDPdx && op <= SpvOpFwidthCoarse);
  }
}

static int has_effect(uint32_t op)
{
  return !has_result(op) || op == SpvOpFunctionCall ||
    (op >= SpvOpAtomicExchange && op <= SpvOpAtomicXor);
}

/* ------------------------------------------------------------------ globals */

static const uint32_t *global_words(Optimizer *o, uint32_t at)
{
  return o->b->sections[SECTION_GLOBALS].words + at;
}

static int read_globals(Optimizer *o)
{
  const SpvSection *g = &o->b->sections[SECTION_GLOBALS];
  for (uint32_t at = 0; at < g->count; at += g->words[at] >> 16) {
    const uint32_t *w = g->words + at;
    uint32_t op = w[0] & 0xFFFF;
    Name n = {.kind = OTHER, .x = at};
    if (op >= SpvOpTypeVoid && op <= SpvOpTypeFunction) {
      n.what = NAME_TYPE;
      n.count = 1;
      if (op == SpvOpTypeBool)
        n.kind = LOGIC;
      else if (op == SpvOpTypeFloat && w[2] == 32)
        n.kind = F32;
      else if (op == SpvOpTypeInt && w[2] == 32)
        n.kind = w[3] ? I32 : U32;
      else if (op == SpvOpTypeVector) {
        n.kind = o->names[w[2]].kind;
        n.count = (uint8_t)w[3];
      }
      o->names[w[1]] = n;
    }
    else {
      const Name *type = &o->names[w[1]];
      n.type = w[1];
      n.what = op == SpvOpVariable ? NAME_GLOBAL : NAME_CONSTANT;
      if (n.what == NAME_CONSTANT) {
        n.kind = type->kind;
        n.count = type->count;
      }
      o->names[w[2]] = n;
    }
  }
  return 0;
}

/* the components in a private variable's type, or 0. */
static uint32_t slots_of(Optimizer *o, uint32_t type, uint8_t *kind)
{
  uint32_t total = 1;
  for (int depth = 0; depth < 4; depth++) {
    const Name *n = &o->names[type];
    if (n->kind < LOGIC) {
      *kind = n->kind;
      return total * n->count;
    }
    const uint32_t *w = global_words(o, n->x);
    if ((w[0] & 0xFFFF) != SpvOpTypeArray)
      return 0;
    uint32_t length = global_words(o, o->names[w[3]].x)[3];
    if (!length || length > MAX_SLOTS || total * length > MAX_SLOTS)
      return 0;
    total *= length;
    type = w[2];
  }
  return 0;
}

static void find_variables(Optimizer *o)
{
  const SpvSection *g = &o->b->sections[SECTION_GLOBALS];
  for (uint32_t at = 0; at < g->count; at += g->words[at] >> 16) {
    const uint32_t *w = g->words + at;
    if (w[0] != (4u << 16 | SpvOpVariable) || w[3] != SpvStorageClassPrivate)
      continue;
    const uint32_t *pointer = global_words(o, o->names[w[1]].x);
    Variable v = {.id = w[2], .slot = o->slot_count, .user = NONE};
    v.size = slots_of(o, pointer[3], &v.kind);
    if (!v.size || o->slot_count + v.size > MAX_SLOTS)
      continue;
    o->names[w[2]].what = NAME_SLOT;
    o->names[w[2]].x = v.slot;
    o->names[w[2]].type = pointer[3];
    o->names[w[2]].members = 1;
    o->slot_count += v.size;
    PUSH(o, variables, v);
  }
  o->slot_variable = grab(o, (o->slot_count + 1) * sizeof(uint32_t));
  if (!o->slot_variable)
    return;
  for (uint32_t i = 0; i < o->variables.count; i++)
    for (uint32_t k = 0; k < o->variables.at[i].size; k++)
      o->slot_variable[o->variables.at[i].slot + k] = i;
}

enum { MARK_PRECISE = 1, MARK_NONUNIFORM = 2, MARK_PER_SAMPLE = 4 };

static int read_annotations(Optimizer *o)
{
  const SpvSection *s = &o->b->sections[SECTION_ANNOTATIONS];
  for (uint32_t at = 0; at < s->count; at += s->words[at] >> 16) {
    const uint32_t *w = s->words + at;
    if ((w[0] & 0xFFFF) != SpvOpDecorate)
      continue;
    if (w[2] == SpvDecorationNoContraction)
      o->marks[w[1]] |= MARK_PRECISE;
    else if (w[2] == SpvDecorationNonUniform)
      o->marks[w[1]] |= MARK_NONUNIFORM;
    else if (o->names[w[1]].what == NAME_FREE)
      return -1;
    else if (w[2] == SpvDecorationSample ||
             (w[2] == SpvDecorationBuiltIn &&
              (w[3] == SpvBuiltInSampleId || w[3] == SpvBuiltInSamplePosition)))
      o->marks[w[1]] |= MARK_PER_SAMPLE;
  }
  return 0;
}

/* ------------------------------------------------------------------ functions */

static Variable *variable_of(Optimizer *o, uint32_t id)
{
  if (id >= o->bound || o->names[id].what != NAME_SLOT)
    return nullptr;
  return &o->variables.at[o->slot_variable[o->names[id].x]];
}

static uint32_t constant_bits(Optimizer *o, uint32_t id, int *known)
{
  const Name *n = &o->names[id];
  const uint32_t *w = global_words(o, n->x);
  *known = n->what == NAME_CONSTANT && n->count == 1 && n->kind < LOGIC &&
    (w[0] & 0xFFFF) == SpvOpConstant;
  return *known ? w[3] : 0;
}

/* a pointer to part of a register with every index known. */
static void name_part(Optimizer *o, const uint32_t *w, uint32_t count)
{
  Variable *v = variable_of(o, w[3]);
  if (!v)
    return;
  uint32_t slot = o->names[w[3]].x, type = o->names[w[3]].type;
  for (uint32_t k = 4; k < count; k++) {
    int known;
    uint32_t at = constant_bits(o, w[k], &known);
    const Name *n = &o->names[type];
    uint8_t kind;
    uint32_t length = n->count, inner = 0, each = 1;
    if (n->kind == OTHER) {
      const uint32_t *t = global_words(o, n->x);
      length = global_words(o, o->names[t[3]].x)[3];
      inner = t[2];
      each = slots_of(o, inner, &kind);
    }
    if (!known || at >= length) {
      v->out = 1;
      return;
    }
    slot += at * each;
    type = inner;
    if (!inner) {
      o->names[w[2]] = (Name){NAME_SLOT, v->kind, 1, 0, slot, 0};
      if (k + 1 != count)
        v->out = 1;
      return;
    }
  }
  o->names[w[2]] = (Name){NAME_SLOT, OTHER, 0, 0, slot, type};
}

/* the components a pointer to a register covers, 0 for whole arrays. */
static uint32_t pointed(Optimizer *o, uint32_t id)
{
  const Name *n = &o->names[id];
  if (n->count == 1)
    return 1;
  const Name *type = &o->names[n->type];
  return type->kind == OTHER ? 0 : type->count;
}

static Function *function_of(Optimizer *o, uint32_t id)
{
  for (uint32_t i = 0; i < o->functions.count; i++)
    if (o->functions.at[i].id == id)
      return &o->functions.at[i];
  return nullptr;
}

static int read_functions(Optimizer *o)
{
  const uint32_t *words = o->words;
  for (uint32_t at = 0; at < o->word_count; at += words[at] >> 16) {
    const uint32_t *w = words + at;
    uint32_t op = w[0] & 0xFFFF;
    if (op == SpvOpFunction) {
      PUSH(o, functions, (Function){.at = at, .id = w[2]});
      o->names[w[2]].what = NAME_KEPT;
    }
  }
  for (uint32_t i = 0; i < o->functions.count && !o->failed; i++) {
    Function *f = &o->functions.at[i];
    uint32_t at = f->at + (words[f->at] >> 16);
    for (;; at += words[at] >> 16) {
      if (at >= o->word_count)
        return -1;
      const uint32_t *w = words + at;
      uint32_t op = w[0] & 0xFFFF, count = w[0] >> 16;
      if (op == SpvOpFunctionEnd)
        break;
      if (op == SpvOpLabel) {
        o->names[w[1]].what = NAME_KEPT;
        continue;
      }
      if (!is_known(op) && !is_lanewise(op))
        return -1;
      if (op == SpvOpReturn) {
        f->returns++;
        f->last_return = at;
      }
      else if (op == SpvOpFunctionCall) {
        Function *callee = function_of(o, w[3]);
        if (!callee || count != 4)
          return -1;
        callee->calls++;
        continue;
      }
      else if (op == SpvOpAccessChain) {
        name_part(o, w, count);
      }
      uint32_t first = has_result(op) ? 3 : 1;
      for (uint32_t k = first; k < count; k++) {
        Variable *v = is_literal(op, k - first) ? nullptr
                                                : variable_of(o, w[k]);
        if (!v)
          continue;
        int fine = (op == SpvOpLoad || op == SpvOpStore) && k == first
          ? pointed(o, w[k]) != 0
          : op == SpvOpAccessChain && k == first;
        if (!fine)
          v->out = 1;
      }
    }
    f->end = at;
  }
  return o->failed ? -1 : 0;
}

/*
 * a function called once whose only return is its last instruction. the
 * compiler leaves a block nothing reaches after each return.
 */
static int is_inlined(Optimizer *o, const Function *f)
{
  if (f->calls != 1 || f->id == o->main)
    return 0;
  uint32_t at = f->last_return;
  if (f->returns == 1)
    return at + 1 == f->end;
  if (f->returns != 2 || at + 1 != f->end || at < 3)
    return 0;
  return o->words[at - 2] == (2u << 16 | SpvOpLabel) &&
    o->words[at - 3] == (1u << 16 | SpvOpReturn);
}

static void flatten(Optimizer *o, const Function *f, uint32_t *label,
                    uint32_t *source, int depth)
{
  const uint32_t *words = o->words;
  uint32_t at = f->at + (words[f->at] >> 16);
  int entry = depth > 0;
  uint32_t own = *source;
  for (; at < f->end && !o->failed; at += words[at] >> 16) {
    const uint32_t *w = words + at;
    uint32_t op = w[0] & 0xFFFF;
    if (op == SpvOpLabel) {
      own = w[1];
      if (entry) {
        entry = 0;
        continue;
      }
      *label = w[1];
    }
    else if (op == SpvOpFunctionCall) {
      const Function *callee = function_of(o, w[3]);
      if (callee->inlined) {
        flatten(o, callee, label, source, depth + 1);
        continue;
      }
    }
    else if (op == SpvOpReturn && depth > 0) {
      return;
    }
    else if (is_terminator(op)) {
      o->parent_of[own] = *label;
    }
    PUSH(o, code, at);
  }
}

static void find_users(Optimizer *o)
{
  for (uint32_t i = 0; i < o->functions.count; i++) {
    const Function *f = &o->functions.at[i];
    for (uint32_t k = 0; k < f->code_count; k++) {
      const uint32_t *w = o->words + o->code.at[f->code + k];
      uint32_t op = w[0] & 0xFFFF;
      if (op != SpvOpLoad && op != SpvOpStore)
        continue;
      Variable *v = variable_of(o, w[op == SpvOpLoad ? 3 : 1]);
      if (!v)
        continue;
      if (v->user == NONE)
        v->user = i;
      else if (v->user != i)
        v->shared = 1;
    }
  }
}

/* ------------------------------------------------------------------ blocks */

static void add_successor(Optimizer *o, Block *b, uint32_t label)
{
  uint32_t to = o->block_of[label];
  for (uint32_t i = 0; i < b->succ_count; i++)
    if (o->links.at[b->succ + i] == to)
      return;
  PUSH(o, links, to);
  b->succ_count++;
}

static int read_blocks(Optimizer *o, const Function *f)
{
  o->blocks.count = 0;
  o->links.count = 0;
  for (uint32_t k = 0; k < f->code_count; k++) {
    const uint32_t *w = o->words + o->code.at[f->code + k];
    if ((w[0] & 0xFFFF) != SpvOpLabel)
      continue;
    o->block_of[w[1]] = o->blocks.count;
    PUSH(o, blocks, (Block){.label = w[1], .first = f->code + k + 1,
                            .merge = NONE, .cont = NONE, .loop = NONE,
                            .idom = NONE, .child = NONE, .sibling = NONE,
                            .frontier = NONE, .phis = NONE});
  }
  for (uint32_t i = 0; i < o->blocks.count && !o->failed; i++) {
    Block *b = &o->blocks.at[i];
    b->succ = o->links.count;
    uint32_t limit = f->code + f->code_count;
    for (b->end = b->first; b->end < limit; b->end++) {
      const uint32_t *w = o->words + o->code.at[b->end];
      uint32_t op = w[0] & 0xFFFF, count = w[0] >> 16;
      if (op == SpvOpSelectionMerge || op == SpvOpLoopMerge) {
        b->merge = o->block_of[w[1]];
        if (op == SpvOpLoopMerge)
          b->cont = o->block_of[w[2]];
      }
      else if (op == SpvOpBranch) {
        add_successor(o, b, w[1]);
      }
      else if (op == SpvOpBranchConditional) {
        add_successor(o, b, w[2]);
        add_successor(o, b, w[3]);
      }
      else if (op == SpvOpSwitch) {
        add_successor(o, b, w[2]);
        for (uint32_t k = 4; k < count; k += 2)
          add_successor(o, b, w[k]);
      }
      if (is_terminator(op))
        break;
      if (op == SpvOpLabel)
        return -1;
    }
    if (b->end == limit)
      return -1;
  }
  return o->failed || !o->blocks.count ? -1 : 0;
}

static uint32_t meet(Optimizer *o, uint32_t a, uint32_t c)
{
  while (a != c) {
    while (o->blocks.at[a].order > o->blocks.at[c].order)
      a = o->blocks.at[a].idom;
    while (o->blocks.at[c].order > o->blocks.at[a].order)
      c = o->blocks.at[c].idom;
  }
  return a;
}

static void add_predecessor(Optimizer *o, uint32_t to, uint32_t from,
                            uint32_t *at)
{
  o->links.at[at[to] + o->blocks.at[to].pred_count++] = from;
}

/* reachable blocks, their order, predecessors and dominators. */
static void order_blocks(Optimizer *o)
{
  Block *blocks = o->blocks.at;
  uint32_t count = o->blocks.count;
  uint32_t *next = grab(o, count * sizeof(uint32_t));
  uint32_t *into = grab(o, count * sizeof(uint32_t));
  if (!next || !into)
    return;
  o->order.count = o->work.count = 0;
  blocks[0].reached = 1;
  PUSH(o, work, 0);
  while (o->work.count && !o->failed) {
    uint32_t b = o->work.at[o->work.count - 1];
    if (next[b] < blocks[b].succ_count) {
      uint32_t to = o->links.at[blocks[b].succ + next[b]++];
      if (!blocks[to].reached) {
        blocks[to].reached = 1;
        PUSH(o, work, to);
      }
      continue;
    }
    o->work.count--;
    PUSH(o, order, b);
  }
  if (o->failed)
    return;
  uint32_t reached = o->order.count;
  for (uint32_t i = 0; i < reached / 2; i++) {
    uint32_t t = o->order.at[i];
    o->order.at[i] = o->order.at[reached - 1 - i];
    o->order.at[reached - 1 - i] = t;
  }

  /* structure needs the merge block and continue target of a header. */
  for (uint32_t i = 0; i < reached; i++) {
    Block *b = &blocks[o->order.at[i]];
    b->order = i;
    b->kept = 1;
    for (uint32_t k = 0; k < b->succ_count; k++)
      into[o->links.at[b->succ + k]]++;
    if (b->merge != NONE)
      blocks[b->merge].kept = 1;
    if (b->cont != NONE) {
      blocks[b->cont].kept = 1;
      if (!blocks[b->cont].reached) {
        blocks[b->cont].loop = o->order.at[i];
        into[o->order.at[i]]++;
      }
    }
  }
  uint32_t total = 0;
  for (uint32_t i = 0; i < count; i++)
    total += into[i];
  uint32_t at = extend_by(o, &o->links, sizeof(uint32_t), total);
  if (o->failed)
    return;
  for (uint32_t i = 0; i < count; i++) {
    blocks[i].pred = at;
    at += into[i];
    into[i] = blocks[i].pred;
  }
  for (uint32_t i = 0; i < reached; i++) {
    uint32_t from = o->order.at[i];
    for (uint32_t k = 0; k < blocks[from].succ_count; k++)
      add_predecessor(o, o->links.at[blocks[from].succ + k], from, into);
    if (blocks[from].cont != NONE && !blocks[blocks[from].cont].reached)
      add_predecessor(o, from, blocks[from].cont, into);
  }

  blocks[0].idom = 0;
  for (int changed = 1; changed;) {
    changed = 0;
    for (uint32_t i = 1; i < reached; i++) {
      Block *b = &blocks[o->order.at[i]];
      uint32_t idom = NONE;
      for (uint32_t k = 0; k < b->pred_count; k++) {
        uint32_t p = o->links.at[b->pred + k];
        if (blocks[p].idom != NONE)
          idom = idom == NONE ? p : meet(o, p, idom);
      }
      if (b->idom != idom) {
        b->idom = idom;
        changed = 1;
      }
    }
  }
  for (uint32_t i = count; i-- > 1;)
    if (blocks[i].reached) {
      Block *up = &blocks[blocks[i].idom];
      blocks[i].sibling = up->child;
      up->child = i;
    }

  o->lists.count = 0;
  for (uint32_t i = 0; i < reached; i++) {
    uint32_t b = o->order.at[i];
    if (blocks[b].pred_count < 2)
      continue;
    for (uint32_t k = 0; k < blocks[b].pred_count; k++) {
      uint32_t p = o->links.at[blocks[b].pred + k];
      if (!blocks[p].reached)
        continue;
      for (; p != blocks[b].idom; p = blocks[p].idom) {
        uint32_t head = blocks[p].frontier;
        if (head != NONE && o->lists.at[head].x == b)
          break;
        blocks[p].frontier = o->lists.count;
        PUSH(o, lists, (Link){b, head});
      }
      if (o->failed)
        return;
    }
  }
}

/* ------------------------------------------------------------------ values */

static uint32_t resolve(Optimizer *o, uint32_t v)
{
  while (o->values.at[v].alias != v) {
    Value *value = &o->values.at[v];
    value->alias = o->values.at[value->alias].alias;
    v = value->alias;
  }
  return v;
}

static uint32_t new_value(Optimizer *o, uint32_t ins, uint8_t lane,
                          uint8_t kind)
{
  uint32_t v = extend(o, &o->values, sizeof(Value));
  o->values.at[v] =
    (Value){.alias = v, .ins = ins, .lane = lane, .kind = kind};
  return v;
}

static uint32_t constant(Optimizer *o, uint8_t kind, uint32_t bits)
{
  uint32_t v = new_value(o, NONE, 0, kind);
  o->values.at[v].bits = bits;
  return v;
}

static int is_constant(Optimizer *o, uint32_t v)
{
  return o->values.at[v].ins == NONE;
}

static int is_bits(Optimizer *o, uint32_t v, uint32_t bits)
{
  return is_constant(o, v) && o->values.at[v].bits == bits;
}

static int same(Optimizer *o, uint32_t a, uint32_t c)
{
  if (a == c)
    return 1;
  const Value *x = &o->values.at[a], *y = &o->values.at[c];
  return x->ins == NONE && y->ins == NONE && x->bits == y->bits &&
    (x->kind == LOGIC) == (y->kind == LOGIC);
}

/* the scalars of an id, 0 when it is not made of them. */
static uint32_t lanes_of(Optimizer *o, uint32_t id, uint32_t *lanes,
                         uint8_t *kind)
{
  const Name *n = &o->names[id];
  *kind = n->kind;
  if (n->what == NAME_LANES) {
    uint32_t count = n->count * n->members;
    for (uint32_t i = 0; i < count; i++)
      lanes[i] = o->refs.at[n->x + i];
    return count;
  }
  if (n->what != NAME_CONSTANT || n->kind == OTHER || n->count > 4)
    return 0;
  uint32_t offset = n->x, count = n->count;
  const uint32_t *w = global_words(o, offset);
  uint32_t op = w[0] & 0xFFFF;
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t *part = global_words(o, offset);
    if (op == SpvOpConstantComposite)
      part = global_words(o, o->names[part[3 + i]].x);
    uint32_t bits = 0;
    switch (part[0] & 0xFFFF) {
      case SpvOpConstant:
        bits = part[3];
        break;
      case SpvOpConstantTrue:
        bits = 1;
        break;
      case SpvOpConstantFalse:
      case SpvOpConstantNull:
        break;
      default:
        return 0;
    }
    lanes[i] = constant(o, n->kind, bits);
  }
  return count;
}

static uint32_t add_refs(Optimizer *o, const uint32_t *lanes, uint32_t n)
{
  uint32_t at = extend_by(o, &o->refs, sizeof(uint32_t), n);
  if (o->failed)
    return 0;
  for (uint32_t i = 0; i < n; i++)
    o->refs.at[at + i] = lanes[i];
  return at;
}

static void name_lanes(Optimizer *o, uint32_t id, const uint32_t *lanes,
                       uint32_t count, uint32_t members, uint8_t kind)
{
  if (o->marks[id] & MARK_NONUNIFORM)
    for (uint32_t i = 0; i < count * members; i++)
      o->values.at[lanes[i]].nonuniform = 1;
  uint32_t at = add_refs(o, lanes, count * members);
  o->names[id] = (Name){NAME_LANES, kind, (uint8_t)count, (uint8_t)members,
                        at, 0};
}

static uint32_t mix(uint32_t h, uint32_t x)
{
  h = (h ^ x) * 0x9E3779B1u;
  return h ^ h >> 15;
}

static uint32_t hash_value(Optimizer *o, uint32_t h, uint32_t v)
{
  return mix(h, is_constant(o, v) ? ~o->values.at[v].bits : v);
}

static uint32_t hash_ins(Optimizer *o, const Ins *ins)
{
  uint32_t h = mix(mix(ins->op, ins->sub), ins->type);
  for (uint32_t i = 0; i < ins->count; i++) {
    const Arg *a = &o->args.at[ins->args + i];
    if (a->tag == ARG_VALUE)
      h = hash_value(o, h, a->x);
    else if (a->tag == ARG_VECTOR)
      for (uint32_t k = 0; k < a->count; k++)
        h = hash_value(o, h, o->refs.at[a->x + k]);
    else
      h = mix(h, a->x);
  }
  return h;
}

static int same_ins(Optimizer *o, const Ins *a, const Ins *c)
{
  uint32_t flags = INS_PRECISE | INS_PAIR | INS_LANEWISE;
  if (a->hash != c->hash || a->op != c->op || a->sub != c->sub ||
      a->type != c->type || a->lanes != c->lanes || a->count != c->count ||
      ((a->flags ^ c->flags) & flags))
    return 0;
  for (uint32_t i = 0; i < a->count; i++) {
    const Arg *x = &o->args.at[a->args + i], *y = &o->args.at[c->args + i];
    if (x->tag != y->tag || x->kind != y->kind || x->count != y->count)
      return 0;
    if (x->tag == ARG_VALUE) {
      if (!same(o, x->x, y->x))
        return 0;
    }
    else if (x->tag == ARG_VECTOR) {
      for (uint32_t k = 0; k < x->count; k++)
        if (!same(o, o->refs.at[x->x + k], o->refs.at[y->x + k]))
          return 0;
    }
    else if (x->x != y->x) {
      return 0;
    }
  }
  return 1;
}

/* an equal instruction of a block that is always run before, or this one. */
static uint32_t add_ins(Optimizer *o, Ins ins, uint8_t kind, int pure)
{
  if (pure) {
    ins.hash = hash_ins(o, &ins);
    uint32_t head = o->table[ins.hash & 1023];
    for (uint32_t i = head; i != NONE; i = o->ins.at[i].chain)
      if (same_ins(o, &o->ins.at[i], &ins)) {
        o->ins.at[i].flags |= ins.flags & INS_NONUNIFORM;
        o->args.count = ins.args;
        return i;
      }
    ins.chain = head;
  }
  uint32_t at = o->ins.count;
  for (uint32_t i = 0; i < ins.lanes; i++) {
    uint32_t v = new_value(o, at, (uint8_t)i, kind);
    if (!i)
      ins.value = v;
  }
  PUSH(o, ins, ins);
  if (pure && !o->failed) {
    o->table[ins.hash & 1023] = at;
    PUSH(o, log, ins.hash & 1023);
  }
  return o->failed ? 0 : at;
}

/* ------------------------------------------------------------------ folding */

static const Ins *maker(Optimizer *o, uint32_t v, uint32_t op)
{
  if (is_constant(o, v))
    return nullptr;
  const Ins *ins = &o->ins.at[o->values.at[v].ins];
  return ins->op == op && ins->flags & INS_LANEWISE ? ins : nullptr;
}

static uint32_t input(Optimizer *o, const Ins *ins, uint32_t k)
{
  return o->args.at[ins->args + k].x;
}

/* the condition of a value that is all ones when it holds and else zero. */
static uint32_t mask_condition(Optimizer *o, uint32_t v)
{
  const Ins *ins = maker(o, v, SpvOpSelect);
  if (!ins || !is_bits(o, input(o, ins, 1), ~0u) ||
      !is_bits(o, input(o, ins, 2), 0))
    return NONE;
  return input(o, ins, 0);
}

static int looks_float(uint32_t bits)
{
  uint32_t exponent = bits >> 23 & 255;
  return exponent > 63 && exponent < 192;
}

/* the type most of the values already have. */
static uint8_t common_kind(Optimizer *o, const uint32_t *v, uint32_t n)
{
  int real = 0;
  for (uint32_t i = 0; i < n; i++) {
    const Value *value = &o->values.at[v[i]];
    if (value->ins != NONE)
      return value->kind;
    real |= looks_float(value->bits) || value->kind == LOGIC;
  }
  if (n && o->values.at[v[0]].kind == LOGIC)
    return LOGIC;
  return real ? F32 : U32;
}

static uint32_t make(Optimizer *o, uint32_t op, uint32_t sub, uint8_t kind,
                     uint8_t from, const uint32_t *v, uint32_t n,
                     uint32_t flags);

static uint32_t make2(Optimizer *o, uint32_t op, uint8_t kind, uint8_t from,
                      uint32_t a, uint32_t c)
{
  uint32_t v[2] = {a, c};
  return make(o, op, 0, kind, from, v, 2, 0);
}

static uint32_t make_select(Optimizer *o, uint32_t cond, uint32_t yes,
                            uint32_t no)
{
  uint32_t v[3] = {cond, yes, no};
  return make(o, SpvOpSelect, 0, U32, U32, v, 3, 0);
}

static uint32_t make_subtract(Optimizer *o, uint32_t a, uint32_t c,
                              uint32_t flags)
{
  uint32_t v[2] = {a, c};
  return make(o, SpvOpFSub, 0, F32, F32, v, 2, flags);
}

static uint32_t make_mask(Optimizer *o, uint32_t cond)
{
  return make_select(o, cond, constant(o, U32, ~0u), constant(o, U32, 0));
}

static uint32_t fold_constants(uint32_t op, uint32_t a, uint32_t c, int *done)
{
  *done = 1;
  switch (op) {
    case SpvOpIAdd:
      return a + c;
    case SpvOpISub:
      return a - c;
    case SpvOpIMul:
      return a * c;
    case SpvOpBitwiseAnd:
      return a & c;
    case SpvOpBitwiseOr:
      return a | c;
    case SpvOpBitwiseXor:
      return a ^ c;
    case SpvOpShiftLeftLogical:
      return c < 32 ? a << c : 0;
    case SpvOpShiftRightLogical:
      return c < 32 ? a >> c : 0;
    case SpvOpIEqual:
      return a == c;
    case SpvOpINotEqual:
      return a != c;
    case SpvOpULessThan:
      return a < c;
    case SpvOpUGreaterThanEqual:
      return a >= c;
    default:
      *done = 0;
      return 0;
  }
}

/* a value that gives the same as the instruction would, or NONE. */
static uint32_t fold(Optimizer *o, uint32_t op, uint32_t sub, uint8_t kind,
                     const uint32_t *v, uint32_t n, uint32_t flags)
{
  if (n == 2 && is_constant(o, v[0]) && is_constant(o, v[1])) {
    int done;
    uint32_t bits = fold_constants(op, o->values.at[v[0]].bits,
                                   o->values.at[v[1]].bits, &done);
    if (done)
      return constant(o, kind, bits);
  }
  switch (op) {
    case SpvOpIAdd: {
      if (is_bits(o, v[1], 0))
        return v[0];
      if (is_bits(o, v[0], 0))
        return v[1];
      const Ins *ins = maker(o, v[0], SpvOpIAdd);
      if (!ins || !is_constant(o, v[1]) || !is_constant(o, input(o, ins, 1)))
        return NONE;
      uint32_t base = input(o, ins, 0);
      uint32_t more = o->values.at[input(o, ins, 1)].bits;
      more += o->values.at[v[1]].bits;
      return make2(o, op, kind, U32, base, constant(o, U32, more));
    }
    case SpvOpISub:
    case SpvOpShiftLeftLogical:
    case SpvOpShiftRightLogical:
    case SpvOpShiftRightArithmetic:
      return is_bits(o, v[1], 0) ? v[0] : NONE;
    case SpvOpIMul:
      if (is_bits(o, v[0], 1) || is_bits(o, v[1], 0))
        return v[1];
      if (is_bits(o, v[1], 1) || is_bits(o, v[0], 0))
        return v[0];
      return NONE;
    case SpvOpBitwiseAnd: {
      for (int i = 0; i < 2; i++) {
        uint32_t other = v[!i], cond = mask_condition(o, v[i]);
        if (is_bits(o, v[i], ~0u) || is_bits(o, other, 0))
          return other;
        if (cond == NONE)
          continue;
        uint32_t second = mask_condition(o, other);
        if (second != NONE)
          return make_mask(
            o, make2(o, SpvOpLogicalAnd, LOGIC, LOGIC, cond, second));
        return make_select(o, cond, other, constant(o, U32, 0));
      }
      return NONE;
    }
    case SpvOpBitwiseOr: {
      if (is_bits(o, v[1], 0) || same(o, v[0], v[1]))
        return v[0];
      if (is_bits(o, v[0], 0))
        return v[1];
      uint32_t a = mask_condition(o, v[0]), c = mask_condition(o, v[1]);
      if (a == NONE || c == NONE)
        return NONE;
      return make_mask(o, make2(o, SpvOpLogicalOr, LOGIC, LOGIC, a, c));
    }
    case SpvOpNot: {
      uint32_t cond = mask_condition(o, v[0]);
      if (is_constant(o, v[0]))
        return constant(o, U32, ~o->values.at[v[0]].bits);
      if (cond == NONE)
        return NONE;
      return make_mask(
        o, make(o, SpvOpLogicalNot, 0, LOGIC, LOGIC, &cond, 1, 0));
    }
    case SpvOpIEqual:
    case SpvOpINotEqual: {
      const Ins *ins = maker(o, v[0], SpvOpSelect);
      if (!ins || !is_bits(o, v[1], 0))
        return NONE;
      uint32_t yes = input(o, ins, 1), no = input(o, ins, 2);
      if (!is_constant(o, yes) || !is_constant(o, no))
        return NONE;
      uint32_t cond = input(o, ins, 0);
      int on = (o->values.at[yes].bits != 0) == (op == SpvOpINotEqual);
      int off = (o->values.at[no].bits != 0) == (op == SpvOpINotEqual);
      if (on == off)
        return constant(o, LOGIC, (uint32_t)on);
      if (on)
        return cond;
      return make(o, SpvOpLogicalNot, 0, LOGIC, LOGIC, &cond, 1, 0);
    }
    case SpvOpLogicalNot: {
      if (is_constant(o, v[0]))
        return constant(o, LOGIC, !o->values.at[v[0]].bits);
      const Ins *ins = &o->ins.at[o->values.at[v[0]].ins];
      if (!(ins->flags & INS_LANEWISE))
        return NONE;
      if (ins->op == SpvOpLogicalNot)
        return input(o, ins, 0);
      uint32_t other = 0;
      switch (ins->op) {
        case SpvOpIEqual:
          other = SpvOpINotEqual;
          break;
        case SpvOpINotEqual:
          other = SpvOpIEqual;
          break;
        case SpvOpULessThan:
          other = SpvOpUGreaterThanEqual;
          break;
        case SpvOpUGreaterThanEqual:
          other = SpvOpULessThan;
          break;
        case SpvOpSLessThan:
          other = SpvOpSGreaterThanEqual;
          break;
        case SpvOpSGreaterThanEqual:
          other = SpvOpSLessThan;
          break;
        default:
          return NONE;
      }
      return make2(o, other, LOGIC, o->args.at[ins->args].kind,
                   input(o, ins, 0), input(o, ins, 1));
    }
    case SpvOpSelect: {
      if (is_constant(o, v[0]))
        return v[o->values.at[v[0]].bits ? 1 : 2];
      if (same(o, v[1], v[2]))
        return v[1];
      const Ins *ins = maker(o, v[0], SpvOpLogicalNot);
      return ins ? make_select(o, input(o, ins, 0), v[2], v[1]) : NONE;
    }
    case SpvOpFAdd:
      for (int i = 0; i < 2; i++) {
        const Ins *ins = maker(o, v[!i], SpvOpFNegate);
        if (ins)
          return make_subtract(o, v[i], input(o, ins, 0), flags);
      }
      return NONE;
    case SpvOpFNegate: {
      if (is_constant(o, v[0]))
        return constant(o, F32, o->values.at[v[0]].bits ^ 0x80000000u);
      const Ins *ins = maker(o, v[0], SpvOpFNegate);
      return ins ? input(o, ins, 0) : NONE;
    }
    case SpvOpExtInst: {
      if (sub != GLSLstd450FAbs)
        return NONE;
      if (is_constant(o, v[0]))
        return constant(o, F32, o->values.at[v[0]].bits & 0x7FFFFFFFu);
      return NONE;
    }
    default:
      return NONE;
  }
}

/* one component's work. from is the kind of every operand but a condition. */
static uint32_t make(Optimizer *o, uint32_t op, uint32_t sub, uint8_t kind,
                     uint8_t from, const uint32_t *v, uint32_t n,
                     uint32_t flags)
{
  uint32_t known = fold(o, op, sub, kind, v, n, flags);
  if (known != NONE)
    return known;
  if (op == SpvOpSelect)
    kind = from = common_kind(o, v + 1, 2);
  Ins ins = {.op = (uint16_t)op, .sub = sub, .lanes = 1, .count = n,
             .type = NONE - kind,
             .flags = (uint8_t)(flags | INS_LANEWISE)};
  int pair = op >= SpvOpIAddCarry && op <= SpvOpSMulExtended;
  if (pair) {
    ins.lanes = 2;
    ins.flags |= INS_PAIR;
  }
  ins.args = extend_by(o, &o->args, sizeof(Arg), n);
  if (o->failed)
    return 0;
  for (uint32_t i = 0; i < n; i++) {
    uint8_t k = op == SpvOpSelect && !i ? LOGIC : from;
    o->args.at[ins.args + i] = (Arg){ARG_VALUE, k, 1, v[i]};
  }
  int derivative = op >= SpvOpDPdx && op <= SpvOpFwidthCoarse;
  uint32_t at = add_ins(o, ins, kind, !derivative);
  return o->ins.at[at].value;
}

/* ------------------------------------------------------------------ reading */

static void set_slot(Optimizer *o, uint32_t slot, uint32_t v)
{
  PUSH(o, undo, (Link){slot, o->current[slot]});
  o->current[slot] = v;
}

static uint32_t load_slot(Optimizer *o, uint32_t slot)
{
  uint8_t kind = o->variables.at[o->slot_variable[slot]].kind;
  Ins ins = {.op = SpvOpLoad, .sub = slot, .lanes = 1, .flags = INS_SLOT,
             .type = NONE - kind};
  uint32_t at = add_ins(o, ins, kind, 0);
  return o->ins.at[at].value;
}

/* what other functions may read goes to memory. */
static void store_slots(Optimizer *o)
{
  for (uint32_t i = 0; i < o->variables.count; i++) {
    const Variable v = o->variables.at[i];
    if (!v.shared || v.out)
      continue;
    for (uint32_t k = 0; k < v.size; k++) {
      uint32_t slot = v.slot + k;
      if (o->stored[slot] != o->function + 1)
        continue;
      Ins ins = {.op = SpvOpStore, .sub = slot, .count = 1,
                 .flags = INS_SLOT | INS_ROOT};
      ins.args = o->args.count;
      PUSH(o, args, (Arg){ARG_VALUE, v.kind, 1, o->current[slot]});
      add_ins(o, ins, 0, 0);
    }
  }
}

static Arg operand(Optimizer *o, uint32_t id)
{
  const Name *n = &o->names[id];
  if (n->what == NAME_LANES)
    return (Arg){n->count == 1 ? ARG_VALUE : ARG_VECTOR, n->kind, n->count,
                 n->count == 1 ? o->refs.at[n->x] : n->x};
  if (n->what == NAME_WHOLE)
    return (Arg){ARG_WHOLE, OTHER, 0, n->x};
  return (Arg){ARG_ID, OTHER, 0, id};
}

static uint32_t storage_of(Optimizer *o, uint32_t pointer)
{
  uint32_t type = o->names[pointer].type;
  return global_words(o, o->names[type].x)[2];
}

static int reads_constant_memory(Optimizer *o, uint32_t pointer)
{
  if (o->names[pointer].what == NAME_SLOT)
    return 0;
  switch (storage_of(o, pointer)) {
    case SpvStorageClassUniformConstant:
    case SpvStorageClassInput:
    case SpvStorageClassUniform:
    case SpvStorageClassPushConstant:
      return 1;
    default:
      return 0;
  }
}

/* an instruction that keeps its shape. */
static void keep(Optimizer *o, const uint32_t *w)
{
  uint32_t op = w[0] & 0xFFFF, count = w[0] >> 16;
  uint32_t first = has_result(op) ? 3 : 1;
  uint32_t id = first == 3 ? w[2] : 0;
  Ins ins = {.op = (uint16_t)op, .count = count - first};
  ins.args = extend_by(o, &o->args, sizeof(Arg), ins.count);
  if (o->failed)
    return;
  for (uint32_t k = 0; k < ins.count; k++)
    o->args.at[ins.args + k] = is_literal(op, k)
      ? (Arg){ARG_LITERAL, OTHER, 0, w[first + k]}
      : operand(o, w[first + k]);
  int pure = is_pure(op);
  if (op == SpvOpLoad) {
    pure = reads_constant_memory(o, w[3]);
    if (o->marks[w[3]] & MARK_PER_SAMPLE)
      ins.flags |= INS_ROOT;
  }
  if (has_effect(op))
    ins.flags |= INS_ROOT;
  if (!id) {
    add_ins(o, ins, 0, 0);
    return;
  }
  const Name type = o->names[w[1]];
  ins.type = w[1];
  if (o->marks[id] & MARK_PRECISE)
    ins.flags |= INS_PRECISE;
  if (type.kind != OTHER) {
    ins.lanes = type.count;
    uint32_t at = add_ins(o, ins, type.kind, pure), lanes[4];
    for (uint32_t i = 0; i < type.count; i++)
      lanes[i] = o->ins.at[at].value + i;
    name_lanes(o, id, lanes, type.count, 1, type.kind);
    return;
  }
  if (o->marks[id] & MARK_NONUNIFORM)
    ins.flags |= INS_NONUNIFORM;
  uint32_t at = add_ins(o, ins, OTHER, pure);
  o->names[id] = (Name){NAME_WHOLE, OTHER, 0, 0, at, w[1]};
}

static int read_lanewise(Optimizer *o, const uint32_t *w)
{
  uint32_t op = w[0] & 0xFFFF, count = w[0] >> 16, first = 3, sub = 0;
  if (op == SpvOpExtInst) {
    sub = w[4];
    first = 5;
    if (!is_lanewise_glsl(sub))
      return 0;
  }
  int pair = op >= SpvOpIAddCarry && op <= SpvOpSMulExtended;
  Name type = o->names[w[1]];
  if (pair)
    type = o->names[global_words(o, type.x)[2]];
  uint32_t n = count - first, lanes[4][MAX_LANES], counts[4];
  uint8_t kinds[4];
  if (type.kind == OTHER || type.count > 4 || n > 4)
    return 0;
  for (uint32_t i = 0; i < n; i++) {
    counts[i] = lanes_of(o, w[first + i], lanes[i], &kinds[i]);
    if (counts[i] != 1 && counts[i] != type.count)
      return 0;
  }
  uint8_t kind = type.kind, from = kinds[op == SpvOpSelect];
  if (ignores_sign(op)) {
    from = U32;
    kind = kind == LOGIC ? LOGIC : U32;
  }
  uint32_t flags = o->marks[w[2]] & MARK_PRECISE ? INS_PRECISE : 0;
  uint32_t out[MAX_LANES];
  for (uint32_t i = 0; i < type.count; i++) {
    uint32_t v[4];
    for (uint32_t k = 0; k < n; k++)
      v[k] = lanes[k][counts[k] == 1 ? 0 : i];
    out[i] = make(o, op, sub, kind, from, v, n, flags);
    if (pair)
      out[type.count + i] = out[i] + 1;
  }
  name_lanes(o, w[2], out, type.count, pair ? 2 : 1, kind);
  return 1;
}

/* moves components without looking at them. */
static int read_move(Optimizer *o, const uint32_t *w)
{
  uint32_t op = w[0] & 0xFFFF, count = w[0] >> 16;
  const Name type = o->names[w[1]];
  uint32_t in[2 * MAX_LANES], out[MAX_LANES], n = 0;
  uint8_t kind;
  if (type.kind == OTHER || type.count > 4)
    return 0;
  switch (op) {
    case SpvOpBitcast:
      n = lanes_of(o, w[3], out, &kind);
      if (n != type.count)
        return 0;
      break;
    case SpvOpCompositeConstruct:
      for (uint32_t k = 3; k < count; k++) {
        uint32_t more = lanes_of(o, w[k], in, &kind);
        if (!more || n + more > 4)
          return 0;
        for (uint32_t i = 0; i < more; i++)
          out[n++] = in[i];
      }
      break;
    case SpvOpCompositeExtract: {
      const Name *from = &o->names[w[3]];
      uint32_t members = from->what == NAME_LANES ? from->members : 1;
      uint32_t total = lanes_of(o, w[3], in, &kind);
      if (!total)
        return 0;
      uint32_t each = total / members, at = w[4];
      n = 1;
      if (members > 1) {
        at *= each;
        if (count == 6)
          at += w[5];
        else
          n = each;
      }
      if (at + n > total)
        return 0;
      for (uint32_t i = 0; i < n; i++)
        out[i] = in[at + i];
      break;
    }
    case SpvOpCompositeInsert: {
      uint32_t one = lanes_of(o, w[3], in, &kind);
      n = lanes_of(o, w[4], out, &kind);
      if (one != 1 || !n || count != 6 || w[5] >= n)
        return 0;
      out[w[5]] = in[0];
      break;
    }
    case SpvOpVectorShuffle: {
      uint32_t a = lanes_of(o, w[3], in, &kind);
      uint32_t c = a ? lanes_of(o, w[4], in + a, &kind) : 0;
      if (!c)
        return 0;
      for (uint32_t k = 5; k < count; k++)
        out[n++] = w[k] < a + c ? in[w[k]] : o->zero;
      break;
    }
    default:
      return 0;
  }
  if (n != type.count)
    return 0;
  name_lanes(o, w[2], out, n, 1, type.kind);
  return 1;
}

static void add_phi(Optimizer *o, uint32_t block, Phi phi, uint8_t kind)
{
  Block *b = &o->blocks.at[block];
  Ins ins = {.op = SpvOpPhi, .lanes = 1, .count = b->pred_count};
  ins.args = extend_by(o, &o->args, sizeof(Arg), ins.count);
  if (o->failed)
    return;
  for (uint32_t i = 0; i < ins.count; i++)
    o->args.at[ins.args + i] = (Arg){.tag = ARG_NONE};
  phi.ins = add_ins(o, ins, kind, 0);
  phi.next = b->phis;
  b->phis = o->phis.count;
  PUSH(o, phis, phi);
}

static void read_phi(Optimizer *o, uint32_t at, const uint32_t *w)
{
  const Name type = o->names[w[1]];
  uint32_t lanes[4];
  if (type.kind == OTHER || type.count > 4) {
    o->failed = 1;
    return;
  }
  for (uint32_t i = 0; i < type.count && !o->failed; i++) {
    add_phi(o, o->block, (Phi){.slot = NONE, .from = at, .lane = i},
            type.kind);
    lanes[i] = o->ins.at[o->ins.count - 1].value;
  }
  if (!o->failed)
    name_lanes(o, w[2], lanes, type.count, 1, type.kind);
}

static void read_instruction(Optimizer *o, uint32_t at)
{
  const uint32_t *w = o->words + at;
  uint32_t op = w[0] & 0xFFFF;
  if (op == SpvOpLoad || op == SpvOpStore) {
    uint32_t pointer = w[op == SpvOpLoad ? 3 : 1];
    const Variable *v = variable_of(o, pointer);
    if (v && !v->out) {
      uint32_t slot = o->names[pointer].x, n = pointed(o, pointer);
      uint32_t lanes[MAX_LANES];
      if (op == SpvOpLoad) {
        for (uint32_t i = 0; i < n; i++)
          lanes[i] = o->current[slot + i];
        name_lanes(o, w[2], lanes, n, 1, v->kind);
        return;
      }
      uint8_t kind;
      if (lanes_of(o, w[2], lanes, &kind) != n)
        o->failed = 1;
      for (uint32_t i = 0; i < n && !o->failed; i++)
        set_slot(o, slot + i, lanes[i]);
      return;
    }
  }
  else if (op == SpvOpAccessChain) {
    const Variable *v = variable_of(o, w[2]);
    if (v && !v->out)
      return;
  }
  else if (op == SpvOpPhi) {
    read_phi(o, at, w);
    return;
  }
  else if (op == SpvOpFunctionCall) {
    store_slots(o);
    keep(o, w);
    for (uint32_t i = 0; i < o->variables.count && !o->failed; i++) {
      const Variable v = o->variables.at[i];
      for (uint32_t k = 0; v.shared && !v.out && k < v.size; k++)
        set_slot(o, v.slot + k, load_slot(o, v.slot + k));
    }
    return;
  }
  else if (op == SpvOpReturn && o->functions.at[o->function].id != o->main) {
    store_slots(o);
  }
  if ((is_lanewise(op) || op == SpvOpExtInst) && read_lanewise(o, w))
    return;
  if (has_result(op) && read_move(o, w))
    return;
  keep(o, w);
}

/* ------------------------------------------------------------------ registers across blocks */

typedef struct Touched {
  uint32_t defs, uses;
} Touched;

/* finds where registers meet, for those read after. */
static void place_phis(Optimizer *o, const Function *f, uint32_t **entry)
{
  uint32_t blocks = o->blocks.count;
  Touched *touched = grab(o, (o->slot_count + 1) * sizeof(Touched));
  uint32_t *seen = grab(o, (o->slot_count + 1) * sizeof(uint32_t));
  uint32_t *live = grab(o, blocks * sizeof(uint32_t));
  uint32_t *def = grab(o, blocks * sizeof(uint32_t));
  uint32_t *placed = grab(o, blocks * sizeof(uint32_t));
  *entry = grab(o, (o->slot_count + 1) * sizeof(uint32_t));
  if (o->failed)
    return;
  for (uint32_t i = 0; i < o->slot_count; i++)
    touched[i] = (Touched){NONE, NONE};
  for (uint32_t i = 0; i < f->code_count; i++) {
    const uint32_t *w = o->words + o->code.at[f->code + i];
    if ((w[0] & 0xFFFF) != SpvOpStore)
      continue;
    const Variable *v = variable_of(o, w[1]);
    for (uint32_t k = 0; v && !v->out && k < pointed(o, w[1]); k++)
      o->stored[o->names[w[1]].x + k] = o->function + 1;
  }
  int is_main = f->id == o->main;
  for (uint32_t i = 0; i < o->order.count && !o->failed; i++) {
    uint32_t b = o->order.at[i];
    const Block *block = &o->blocks.at[b];
    for (uint32_t c = block->first; c <= block->end; c++) {
      const uint32_t *w = o->words + o->code.at[c];
      uint32_t op = w[0] & 0xFFFF;
      int call = op == SpvOpFunctionCall;
      if (call || (op == SpvOpReturn && !is_main)) {
        for (uint32_t k = 0; k < o->slot_count; k++) {
          const Variable *v = &o->variables.at[o->slot_variable[k]];
          if (!v->shared || v->out)
            continue;
          if (seen[k] != b + 1 && o->stored[k] == o->function + 1) {
            PUSH(o, lists, (Link){b, touched[k].uses});
            touched[k].uses = o->lists.count - 1;
          }
          if (call && seen[k] != b + 1) {
            seen[k] = b + 1;
            PUSH(o, lists, (Link){b, touched[k].defs});
            touched[k].defs = o->lists.count - 1;
          }
        }
        continue;
      }
      if (op != SpvOpLoad && op != SpvOpStore)
        continue;
      uint32_t pointer = w[op == SpvOpLoad ? 3 : 1];
      const Variable *v = variable_of(o, pointer);
      if (!v || v->out)
        continue;
      uint32_t slot = o->names[pointer].x, n = pointed(o, pointer);
      for (uint32_t k = slot; k < slot + n; k++) {
        if (seen[k] == b + 1)
          continue;
        uint32_t *head = op == SpvOpLoad ? &touched[k].uses : &touched[k].defs;
        if (*head == NONE || o->lists.at[*head].x != b) {
          PUSH(o, lists, (Link){b, *head});
          *head = o->lists.count - 1;
        }
        if (op == SpvOpStore)
          seen[k] = b + 1;
      }
    }
  }
  for (uint32_t k = 0; k < o->slot_count && !o->failed; k++) {
    if (touched[k].uses == NONE)
      continue;
    uint32_t stamp = k + 1;
    for (uint32_t i = touched[k].defs; i != NONE; i = o->lists.at[i].next)
      def[o->lists.at[i].x] = stamp;
    o->work.count = 0;
    for (uint32_t i = touched[k].uses; i != NONE; i = o->lists.at[i].next) {
      uint32_t b = o->lists.at[i].x;
      if (live[b] != stamp) {
        live[b] = stamp;
        PUSH(o, work, b);
      }
    }
    while (o->work.count) {
      const Block *b = &o->blocks.at[o->work.at[--o->work.count]];
      for (uint32_t i = 0; i < b->pred_count; i++) {
        uint32_t p = o->links.at[b->pred + i];
        if (!o->blocks.at[p].reached || def[p] == stamp || live[p] == stamp)
          continue;
        live[p] = stamp;
        PUSH(o, work, p);
      }
    }
    (*entry)[k] = live[0] == stamp;
    for (uint32_t i = touched[k].defs; i != NONE; i = o->lists.at[i].next)
      PUSH(o, work, o->lists.at[i].x);
    while (o->work.count && !o->failed) {
      uint32_t b = o->work.at[--o->work.count];
      for (uint32_t i = o->blocks.at[b].frontier; i != NONE;
           i = o->lists.at[i].next) {
        uint32_t to = o->lists.at[i].x;
        if (live[to] != stamp || placed[to] == stamp)
          continue;
        placed[to] = stamp;
        add_phi(o, to, (Phi){.slot = k},
                o->variables.at[o->slot_variable[k]].kind);
        if (def[to] != stamp)
          PUSH(o, work, to);
      }
    }
  }
}

static uint32_t predecessor_index(Optimizer *o, uint32_t block, uint32_t from)
{
  const Block *b = &o->blocks.at[block];
  for (uint32_t i = 0; i < b->pred_count; i++)
    if (o->links.at[b->pred + i] == from)
      return i;
  return NONE;
}

static void leave_block(Optimizer *o, uint32_t undo, uint32_t log)
{
  while (o->undo.count > undo) {
    Link l = o->undo.at[--o->undo.count];
    o->current[l.x] = l.next;
  }
  while (o->log.count > log) {
    uint32_t bucket = o->log.at[--o->log.count];
    o->table[bucket] = o->ins.at[o->table[bucket]].chain;
  }
}

static void enter_block(Optimizer *o, uint32_t index)
{
  o->block = index;
  for (uint32_t i = o->blocks.at[index].phis; i != NONE;
       i = o->phis.at[i].next)
    set_slot(o, o->phis.at[i].slot,
             o->ins.at[o->phis.at[i].ins].value);
  o->blocks.at[index].ins = o->ins.count;
  if (!index) {
    const uint32_t *entry = o->stored + o->slot_count;
    for (uint32_t k = 0; k < o->slot_count && !o->failed; k++)
      if (entry[k])
        o->current[k] = load_slot(o, k);
  }
  for (uint32_t c = o->blocks.at[index].first;
       c <= o->blocks.at[index].end && !o->failed; c++)
    read_instruction(o, o->code.at[c]);
  Block *b = &o->blocks.at[index];
  b->ins_end = o->ins.count;
  for (uint32_t i = 0; i < b->succ_count && !o->failed; i++) {
    uint32_t to = o->links.at[b->succ + i];
    uint32_t k = predecessor_index(o, to, index);
    for (uint32_t p = o->blocks.at[to].phis; p != NONE;
         p = o->phis.at[p].next) {
      const Phi *phi = &o->phis.at[p];
      if (phi->slot != NONE)
        o->args.at[o->ins.at[phi->ins].args + k] =
          (Arg){ARG_VALUE, 0, 1, o->current[phi->slot]};
    }
  }
}

/* visits the dominator tree, so that what a block reads is known. */
static void read_function(Optimizer *o)
{
  typedef struct Frame {
    uint32_t block, undo, log;
  } Frame;
  Frame *stack = grab(o, (o->blocks.count + 1) * sizeof(Frame));
  uint32_t *next = grab(o, o->blocks.count * sizeof(uint32_t));
  if (o->failed)
    return;
  for (uint32_t i = 0; i < 1024; i++)
    o->table[i] = NONE;
  o->undo.count = o->log.count = 0;
  uint32_t depth = 1;
  stack[0] = (Frame){0, 0, 0};
  enter_block(o, 0);
  next[0] = o->blocks.at[0].child;
  while (depth && !o->failed) {
    Frame *top = &stack[depth - 1];
    uint32_t child = next[top->block];
    if (child == NONE) {
      leave_block(o, top->undo, top->log);
      depth--;
      continue;
    }
    next[top->block] = o->blocks.at[child].sibling;
    stack[depth++] = (Frame){child, o->undo.count, o->log.count};
    enter_block(o, child);
    next[child] = o->blocks.at[child].child;
  }
}

static void finish_phis(Optimizer *o)
{
  for (uint32_t b = 0; b < o->blocks.count; b++)
    for (uint32_t p = o->blocks.at[b].phis; p != NONE;
         p = o->phis.at[p].next) {
      const Phi *phi = &o->phis.at[p];
      if (phi->slot != NONE)
        continue;
      const uint32_t *w = o->words + phi->from;
      for (uint32_t k = 3; k + 1 < w[0] >> 16; k += 2) {
        uint32_t lanes[MAX_LANES];
        uint8_t kind;
        uint32_t from = o->block_of[o->parent_of[w[k + 1]]];
        uint32_t at = predecessor_index(o, b, from);
        if (at == NONE || !o->blocks.at[from].reached)
          continue;
        if (lanes_of(o, w[k], lanes, &kind) <= phi->lane) {
          o->failed = 1;
          return;
        }
        o->args.at[o->ins.at[phi->ins].args + at] =
          (Arg){ARG_VALUE, 0, 1, lanes[phi->lane]};
      }
    }

  /* one that only ever has a single value is that value. */
  for (int changed = 1; changed;) {
    changed = 0;
    for (uint32_t p = 0; p < o->phis.count; p++) {
      const Ins *ins = &o->ins.at[o->phis.at[p].ins];
      if (o->values.at[ins->value].alias != ins->value)
        continue;
      uint32_t only = NONE;
      int several = 0;
      for (uint32_t i = 0; i < ins->count && !several; i++) {
        const Arg *a = &o->args.at[ins->args + i];
        if (a->tag != ARG_VALUE)
          continue;
        uint32_t v = resolve(o, a->x);
        if (v == ins->value)
          continue;
        if (only == NONE)
          only = v;
        else
          several = !same(o, only, v);
      }
      if (several)
        continue;
      if (only == NONE)
        only = o->values.at[ins->value].kind == LOGIC
          ? constant(o, LOGIC, 0) : o->zero;
      o->values.at[ins->value].alias = only;
      o->values.at[only].nonuniform |= o->values.at[ins->value].nonuniform;
      changed = 1;
    }
  }

  /* a register was called a float until now. */
  for (int round = 0; round < 3; round++)
    for (uint32_t p = 0; p < o->phis.count; p++) {
      const Ins *ins = &o->ins.at[o->phis.at[p].ins];
      Value *value = &o->values.at[ins->value];
      if (value->alias != ins->value || value->kind == LOGIC)
        continue;
      uint32_t votes[KINDS] = {0};
      int real = 0;
      for (uint32_t i = 0; i < ins->count; i++) {
        const Arg *a = &o->args.at[ins->args + i];
        if (a->tag != ARG_VALUE)
          continue;
        const Value *v = &o->values.at[resolve(o, a->x)];
        if (v->ins == NONE)
          real |= looks_float(v->bits);
        else if (v->ins != value->ins &&
                 (round || o->ins.at[v->ins].op != SpvOpPhi))
          votes[v->kind]++;
      }
      uint32_t whole = votes[U32] + votes[I32];
      if (votes[F32] > whole)
        value->kind = F32;
      else if (whole)
        value->kind = votes[I32] > votes[U32] ? I32 : U32;
      else if (!round)
        value->kind = real ? F32 : U32;
    }
  for (uint32_t p = 0; p < o->phis.count; p++) {
    const Ins *ins = &o->ins.at[o->phis.at[p].ins];
    for (uint32_t i = 0; i < ins->count; i++)
      o->args.at[ins->args + i].kind = o->values.at[ins->value].kind;
  }
}

/* ------------------------------------------------------------------ what is needed */

static void need_ins(Optimizer *o, uint32_t at)
{
  if (o->ins.at[at].flags & INS_LIVE)
    return;
  o->ins.at[at].flags |= INS_LIVE;
  PUSH(o, work, at);
}

static void need_value(Optimizer *o, uint32_t v, uint8_t kind)
{
  Value *value = &o->values.at[resolve(o, v)];
  if (value->ins == NONE)
    return;
  value->need |= (uint8_t)(1u << kind);
  need_ins(o, value->ins);
}

/* the instruction whose result these scalars are, in order, or NONE. */
static uint32_t whole_result(Optimizer *o, const uint32_t *refs, uint32_t n,
                             uint8_t kind)
{
  uint32_t first = resolve(o, refs[0]);
  const Value *value = &o->values.at[first];
  if (value->ins == NONE || value->lane || value->kind != kind)
    return NONE;
  const Ins *ins = &o->ins.at[value->ins];
  if (ins->lanes != n || ins->flags & INS_PAIR)
    return NONE;
  for (uint32_t i = 1; i < n; i++)
    if (resolve(o, refs[i]) != first + i)
      return NONE;
  return value->ins;
}

static void find_needed(Optimizer *o)
{
  o->work.count = 0;
  for (uint32_t b = 0; b < o->blocks.count; b++) {
    const Block *block = &o->blocks.at[b];
    for (uint32_t i = block->ins; block->reached && i < block->ins_end; i++)
      if (o->ins.at[i].flags & INS_ROOT)
        need_ins(o, i);
  }
  while (o->work.count && !o->failed) {
    const Ins ins = o->ins.at[o->work.at[--o->work.count]];
    for (uint32_t i = 0; i < ins.count; i++) {
      const Arg a = o->args.at[ins.args + i];
      if (a.tag == ARG_VALUE) {
        need_value(o, a.x, a.kind);
      }
      else if (a.tag == ARG_WHOLE) {
        need_ins(o, a.x);
      }
      else if (a.tag == ARG_VECTOR) {
        uint32_t whole =
          whole_result(o, o->refs.at + a.x, a.count, a.kind);
        if (whole != NONE)
          need_ins(o, whole);
        else
          for (uint32_t k = 0; k < a.count; k++)
            need_value(o, o->refs.at[a.x + k], a.kind);
      }
    }
  }
}

/* ------------------------------------------------------------------ writing */

static void use(Optimizer *o, uint32_t id)
{
  PUSH(o, uses, id);
}

/* the ids the old code had come first. */
static uint32_t fresh_id(Optimizer *o)
{
  while (o->fresh < o->bound) {
    uint32_t id = o->fresh++;
    uint8_t what = o->names[id].what;
    if (id == o->b->glsl || what == NAME_KEPT || what == NAME_TYPE ||
        what == NAME_CONSTANT || what == NAME_GLOBAL)
      continue;
    if (what == NAME_SLOT && o->names[id].members)
      continue;
    return id;
  }
  return spv_id(o->b);
}

static uint32_t type_of(Optimizer *o, uint8_t kind, uint32_t n)
{
  SpvBuilder *b = o->b;
  uint32_t scalar = kind == F32 ? spv_type_float(b, 32)
    : kind == LOGIC ? spv_type_bool(b) : spv_type_int(b, 32, kind == I32);
  uint32_t id = spv_type_vector(b, scalar, n);
  use(o, id);
  return id;
}

static uint32_t constant_id(Optimizer *o, uint8_t kind, uint32_t bits)
{
  uint32_t id = kind == LOGIC ? spv_const_bool(o->b, bits != 0)
                             : spv_const(o->b, type_of(o, kind, 1), bits);
  use(o, id);
  return id;
}

static uint32_t value_id(Optimizer *o, uint32_t v, uint8_t kind)
{
  Value *value = &o->values.at[resolve(o, v)];
  if (value->id[kind])
    return value->id[kind];
  uint32_t id = value->ins == NONE ? constant_id(o, kind, value->bits)
                                   : fresh_id(o);
  value->id[kind] = id;
  if (value->ins != NONE && value->nonuniform)
    PUSH(o, decorated, (Link){id, SpvDecorationNonUniform});
  return id;
}

static void write(Optimizer *o, uint32_t op, const uint32_t *w, uint32_t n)
{
  spv_emit(o->b, SECTION_FUNCTIONS, op, w, n);
}

static void write3(Optimizer *o, uint32_t op, uint32_t a, uint32_t c,
                   uint32_t d)
{
  uint32_t w[3] = {a, c, d};
  write(o, op, w, 3);
}

static void write4(Optimizer *o, uint32_t op, uint32_t a, uint32_t c,
                   uint32_t d, uint32_t e)
{
  uint32_t w[4] = {a, c, d, e};
  write(o, op, w, 4);
}

static uint32_t vector_id(Optimizer *o, const uint32_t *refs, uint32_t n,
                          uint8_t kind)
{
  uint32_t whole = whole_result(o, refs, n, kind);
  if (whole != NONE)
    return o->ins.at[whole].id;
  uint32_t w[6], constants = 0;
  for (uint32_t i = 0; i < n; i++) {
    w[2 + i] = value_id(o, refs[i], kind);
    constants += is_constant(o, resolve(o, refs[i]));
  }
  w[0] = type_of(o, kind, n);
  if (constants == n) {
    uint32_t id = spv_const_composite(o->b, w[0], w + 2, n);
    use(o, id);
    return id;
  }
  w[1] = fresh_id(o);
  write(o, SpvOpCompositeConstruct, w, 2 + n);
  return w[1];
}

/* the types and components other instructions want of a result. */
static void write_lanes(Optimizer *o, const Ins *ins, uint32_t id)
{
  uint8_t kind = o->values.at[ins->value].kind;
  if (ins->lanes == 1) {
    for (uint8_t k = 0; k < LOGIC; k++)
      if (k != kind && o->values.at[ins->value].need & 1u << k)
        write3(o, SpvOpBitcast, type_of(o, k, 1),
               value_id(o, ins->value, k), id);
    return;
  }
  for (uint8_t k = 0; k < KINDS; k++) {
    uint32_t wanted = 0, from = id, taken = kind;
    for (uint32_t i = 0; i < ins->lanes; i++)
      wanted += o->values.at[ins->value + i].need >> k & 1;
    if (!wanted)
      continue;
    if (k != kind && wanted > 1) {
      from = fresh_id(o);
      taken = k;
      write3(o, SpvOpBitcast, type_of(o, k, ins->lanes), from, id);
    }
    for (uint32_t i = 0; i < ins->lanes; i++) {
      uint32_t v = ins->value + i;
      if (!(o->values.at[v].need >> k & 1))
        continue;
      uint32_t out = value_id(o, v, k);
      if (taken == k) {
        write4(o, SpvOpCompositeExtract, type_of(o, k, 1), out, from, i);
        continue;
      }
      uint32_t part = fresh_id(o);
      write4(o, SpvOpCompositeExtract, type_of(o, kind, 1), part, id, i);
      write3(o, SpvOpBitcast, type_of(o, k, 1), out, part);
    }
  }
}

static uint32_t slot_pointer(Optimizer *o, uint32_t slot)
{
  const Variable *v = &o->variables.at[o->slot_variable[slot]];
  uint32_t type = o->names[v->id].type, left = slot - v->slot, n = 3;
  use(o, v->id);
  uint32_t w[8] = {0, 0, v->id};
  for (;;) {
    const Name *t = &o->names[type];
    uint32_t each = 1, inner = 0;
    if (t->kind == OTHER) {
      uint8_t kind;
      inner = global_words(o, t->x)[2];
      each = slots_of(o, inner, &kind);
    }
    else if (t->count == 1) {
      break;
    }
    w[n++] = constant_id(o, U32, left / each);
    left %= each;
    if (!inner)
      break;
    type = inner;
  }
  if (n == 3)
    return v->id;
  w[0] = spv_type_pointer(o->b, SpvStorageClassPrivate,
                          type_of(o, v->kind, 1));
  use(o, w[0]);
  w[1] = fresh_id(o);
  write(o, SpvOpAccessChain, w, n);
  return w[1];
}

static void write_pair(Optimizer *o, Ins *ins, const uint32_t *in)
{
  uint8_t kind = o->values.at[ins->value].kind;
  uint32_t type = type_of(o, kind, 1);
  if (!o->values.at[ins->value + 1].need) {
    uint32_t op = ins->op == SpvOpIAddCarry ? SpvOpIAdd
      : ins->op == SpvOpISubBorrow ? SpvOpISub : SpvOpIMul;
    uint32_t id = value_id(o, ins->value, kind);
    write4(o, op, type, id, in[0], in[1]);
    for (uint8_t k = 0; k < LOGIC; k++)
      if (k != kind && o->values.at[ins->value].need & 1u << k)
        write3(o, SpvOpBitcast, type_of(o, k, 1),
               value_id(o, ins->value, k), id);
    return;
  }
  uint32_t members[2] = {type, type};
  uint32_t pair = spv_type_struct(o->b, members, 2), id = fresh_id(o);
  use(o, pair);
  write4(o, ins->op, pair, id, in[0], in[1]);
  for (uint32_t i = 0; i < 2; i++) {
    uint8_t need = o->values.at[ins->value + i].need;
    if (!need)
      continue;
    uint32_t part = value_id(o, ins->value + i, kind);
    write4(o, SpvOpCompositeExtract, type, part, id, i);
    for (uint8_t k = 0; k < LOGIC; k++)
      if (k != kind && need & 1u << k)
        write3(o, SpvOpBitcast, type_of(o, k, 1),
               value_id(o, ins->value + i, k), part);
  }
}

static uint32_t arg_word(Optimizer *o, const Arg *a)
{
  switch (a->tag) {
    case ARG_ID:
      use(o, a->x);
      return a->x;
    case ARG_WHOLE:
      return o->ins.at[a->x].id;
    case ARG_VALUE:
      return value_id(o, a->x, a->kind);
    case ARG_VECTOR:
      return vector_id(o, o->refs.at + a->x, a->count, a->kind);
    default:
      return a->x;
  }
}

static void write_ins(Optimizer *o, uint32_t at, uint32_t *w)
{
  Ins *ins = &o->ins.at[at];
  if (ins->flags & INS_SLOT) {
    uint32_t pointer = slot_pointer(o, ins->sub);
    if (ins->op == SpvOpStore) {
      w[0] = pointer;
      w[1] = arg_word(o, &o->args.at[ins->args]);
      write(o, SpvOpStore, w, 2);
      return;
    }
    uint8_t kind = o->values.at[ins->value].kind;
    uint32_t id = value_id(o, ins->value, kind);
    write3(o, SpvOpLoad, type_of(o, kind, 1), id, pointer);
    write_lanes(o, ins, id);
    return;
  }
  uint32_t n = has_result(ins->op) ? 2 : 0, start = n;
  if (ins->op == SpvOpExtInst && ins->flags & INS_LANEWISE) {
    w[n++] = o->b->glsl;
    w[n++] = ins->sub;
  }
  for (uint32_t i = 0; i < ins->count; i++)
    w[n++] = arg_word(o, &o->args.at[ins->args + i]);
  if (ins->flags & INS_PAIR) {
    write_pair(o, ins, w + 2);
    return;
  }
  if (!start) {
    write(o, ins->op, w, n);
    return;
  }
  if (ins->lanes) {
    uint8_t kind = o->values.at[ins->value].kind;
    w[0] = type_of(o, kind, ins->lanes);
    ins->id = ins->lanes == 1 ? value_id(o, ins->value, kind) : fresh_id(o);
  }
  else {
    w[0] = ins->type;
    use(o, ins->type);
    ins->id = fresh_id(o);
    if (ins->flags & INS_NONUNIFORM)
      PUSH(o, decorated, (Link){ins->id, SpvDecorationNonUniform});
  }
  w[1] = ins->id;
  if (ins->flags & INS_PRECISE)
    PUSH(o, decorated, (Link){ins->id, SpvDecorationNoContraction});
  write(o, ins->op, w, n);
  if (ins->lanes)
    write_lanes(o, ins, ins->id);
}

static void write_function(Optimizer *o, const Function *f)
{
  uint32_t most = 8;
  for (uint32_t i = 0; i < o->ins.count; i++)
    if (o->ins.at[i].count + 8 > most)
      most = o->ins.at[i].count + 8;
  for (uint32_t i = 0; i < o->blocks.count; i++)
    if (o->blocks.at[i].pred_count * 2 + 8 > most)
      most = o->blocks.at[i].pred_count * 2 + 8;
  uint32_t *w = grab(o, most * sizeof(uint32_t));
  if (!w)
    return;
  const uint32_t *head = o->words + f->at;
  use(o, head[1]);
  use(o, head[4]);
  write(o, SpvOpFunction, head + 1, 4);
  for (uint32_t i = 0; i < o->blocks.count && !o->failed; i++) {
    const Block *b = &o->blocks.at[i];
    if (!b->kept)
      continue;
    write(o, SpvOpLabel, &b->label, 1);
    if (!b->reached) {
      if (b->loop != NONE)
        write(o, SpvOpBranch, &o->blocks.at[b->loop].label, 1);
      else
        write(o, SpvOpUnreachable, nullptr, 0);
      continue;
    }
    for (uint32_t p = b->phis; p != NONE; p = o->phis.at[p].next) {
      const Ins *ins = &o->ins.at[o->phis.at[p].ins];
      if (!(ins->flags & INS_LIVE))
        continue;
      uint8_t kind = o->values.at[ins->value].kind;
      uint32_t n = 0;
      w[n++] = type_of(o, kind, 1);
      w[n++] = value_id(o, ins->value, kind);
      for (uint32_t k = 0; k < ins->count; k++) {
        const Arg *a = &o->args.at[ins->args + k];
        w[n++] = a->tag == ARG_VALUE ? value_id(o, a->x, kind)
                                     : constant_id(o, kind, 0);
        w[n++] = o->blocks.at[o->links.at[b->pred + k]].label;
      }
      write(o, SpvOpPhi, w, n);
    }
    for (uint32_t p = b->phis; p != NONE; p = o->phis.at[p].next) {
      const Ins *ins = &o->ins.at[o->phis.at[p].ins];
      if (ins->flags & INS_LIVE)
        write_lanes(o, ins,
                    value_id(o, ins->value, o->values.at[ins->value].kind));
    }
    for (uint32_t k = b->ins; k < b->ins_end && !o->failed; k++)
      if (o->ins.at[k].flags & INS_LIVE && o->ins.at[k].op != SpvOpPhi)
        write_ins(o, k, w);
  }
  write(o, SpvOpFunctionEnd, nullptr, 0);
}

/* ------------------------------------------------------------------ the module */

/* whether word k of a type, constant or variable is an id. */
static int global_has_id(uint32_t op, uint32_t k)
{
  switch (op) {
    case SpvOpTypeInt:
    case SpvOpTypeFloat:
      return 0;
    case SpvOpTypeVector:
    case SpvOpTypeMatrix:
    case SpvOpTypeImage:
      return k == 2;
    case SpvOpTypePointer:
      return k == 3;
    case SpvOpConstant:
      return k == 1;
    case SpvOpVariable:
      return k == 1 || k == 4;
    default:
      return op > SpvOpTypeFunction ? k != 2 : k != 1;
  }
}

/* drops the types, constants and variables nothing has a use for. */
static void drop_globals(Optimizer *o, uint8_t *used)
{
  SpvSection *g = &o->b->sections[SECTION_GLOBALS];
  uint32_t count = 0, at = 0;
  for (; at < g->count; at += g->words[at] >> 16)
    count++;
  uint32_t *starts = grab(o, (count + 1) * sizeof(uint32_t));
  if (!starts)
    return;
  at = count = 0;
  for (; at < g->count; at += g->words[at] >> 16)
    starts[count++] = at;
  for (uint32_t i = count; i-- > 0;) {
    const uint32_t *w = g->words + starts[i];
    uint32_t op = w[0] & 0xFFFF;
    if (!used[w[op > SpvOpTypeFunction ? 2 : 1]])
      continue;
    for (uint32_t k = 1; k < w[0] >> 16; k++)
      if (global_has_id(op, k))
        used[w[k]] = 1;
  }
  uint32_t to = 0;
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t *w = g->words + starts[i];
    uint32_t op = w[0] & 0xFFFF, n = w[0] >> 16;
    if (!used[w[op > SpvOpTypeFunction ? 2 : 1]])
      continue;
    __builtin_memmove(g->words + to, w, n * sizeof(uint32_t));
    to += n;
  }
  g->count = to;
  if (o->b->cache)
    __builtin_memset(o->b->cache, 0,
                     o->b->cache_capacity * sizeof(*o->b->cache));
  o->b->cache_count = 0;
}

static void write_annotations(Optimizer *o, const uint8_t *used)
{
  SpvSection *s = &o->b->sections[SECTION_ANNOTATIONS];
  uint32_t to = 0;
  for (uint32_t at = 0, n; at < s->count; at += n) {
    const uint32_t *w = s->words + at;
    n = w[0] >> 16;
    int moved = (w[0] & 0xFFFF) == SpvOpDecorate &&
      (w[2] == SpvDecorationNoContraction || w[2] == SpvDecorationNonUniform);
    if (moved || !used[w[1]])
      continue;
    __builtin_memmove(s->words + to, w, n * sizeof(uint32_t));
    to += n;
  }
  s->count = to;
  for (uint32_t i = 0; i < o->decorated.count; i++)
    spv_decorate(o->b, o->decorated.at[i].x, o->decorated.at[i].next, nullptr,
                 0);
}

#define START(o, list) \
  (extend((o), &(o)->list, sizeof(*(o)->list.at)), (o)->list.count = 0)

static int run(Optimizer *o)
{
  START(o, functions);
  START(o, variables);
  START(o, code);
  START(o, values);
  START(o, ins);
  START(o, args);
  START(o, refs);
  START(o, uses);
  START(o, decorated);
  START(o, blocks);
  START(o, links);
  START(o, order);
  START(o, lists);
  START(o, phis);
  START(o, work);
  START(o, undo);
  START(o, log);
  uint32_t bound = o->bound;
  o->names = grab(o, bound * sizeof(Name));
  o->marks = grab(o, bound);
  o->block_of = grab(o, bound * sizeof(uint32_t));
  o->parent_of = grab(o, bound * sizeof(uint32_t));
  if (o->failed || read_globals(o) || read_annotations(o))
    return -1;
  find_variables(o);
  if (o->failed || read_functions(o))
    return -1;
  for (uint32_t i = 0; i < o->functions.count; i++)
    o->functions.at[i].inlined =
      (uint8_t)is_inlined(o, &o->functions.at[i]);
  for (uint32_t i = 0; i < o->functions.count; i++) {
    Function *f = &o->functions.at[i];
    if (f->inlined)
      continue;
    uint32_t label = 0, source = 0;
    f->code = o->code.count;
    flatten(o, f, &label, &source, 0);
    f->code_count = o->code.count - f->code;
  }
  find_users(o);
  o->current = grab(o, (o->slot_count + 1) * sizeof(uint32_t));
  if (o->failed)
    return -1;

  for (uint32_t i = 0; i < o->functions.count; i++) {
    const Function *f = &o->functions.at[i];
    if (f->inlined)
      continue;
    o->function = i;
    o->values.count = o->ins.count = o->args.count = 0;
    o->refs.count = o->phis.count = 0;
    o->zero = constant(o, U32, 0);
    o->stored = grab(o, (2 * o->slot_count + 1) * sizeof(uint32_t));
    if (o->failed || read_blocks(o, f))
      return -1;
    order_blocks(o);
    uint32_t *entry;
    if (o->failed)
      return -1;
    place_phis(o, f, &entry);
    if (o->failed)
      return -1;
    for (uint32_t k = 0; k < o->slot_count; k++) {
      const Variable *v = &o->variables.at[o->slot_variable[k]];
      o->current[k] = o->zero;
      o->stored[o->slot_count + k] =
        entry[k] && v->shared && f->id != o->main;
    }
    read_function(o);
    if (o->failed)
      return -1;
    finish_phis(o);
    if (o->failed)
      return -1;
    find_needed(o);
    if (o->failed)
      return -1;
    write_function(o, f);
    if (o->failed || o->b->failed)
      return -1;
  }
  return 0;
}

/*
 * registers become values. the compiler writes every register component to a
 * private variable and reads it back as floats, and a driver spends more time
 * on that than on the shader. each function is read into scalar values that
 * know their bits but no type, dead and repeated work goes, and the rest is
 * written again with a type given where one is needed.
 */
void spv_optimize(SpvBuilder *b, uint32_t main, uint32_t *interface,
                  uint32_t *interface_count)
{
  if (b->failed)
    return;
  Optimizer *o = mime_alloc(b->alloc, sizeof(*o));
  if (!o)
    return;
  __builtin_memset(o, 0, sizeof(*o));
  SpvSection *functions = &b->sections[SECTION_FUNCTIONS];
  SpvSection old = *functions;
  o->b = b;
  o->alloc = b->alloc;
  o->main = main;
  o->words = old.words;
  o->word_count = (uint32_t)old.count;
  o->bound = b->next_id;
  o->fresh = 1;
  *functions = (SpvSection){0};

  uint8_t *used = nullptr;
  int done = !run(o);
  if (done)
    used = grab(o, b->next_id);
  if (used) {
    for (uint32_t i = 0; i < o->uses.count; i++)
      used[o->uses.at[i]] = 1;
    for (uint32_t i = 0; i < *interface_count; i++)
      if (o->marks[interface[i]] & MARK_PER_SAMPLE)
        used[interface[i]] = 1;
    drop_globals(o, used);
  }
  if (used && !o->failed) {
    write_annotations(o, used);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < *interface_count; i++)
      if (used[interface[i]])
        interface[kept++] = interface[i];
    *interface_count = kept;
    mime_free(b->alloc, old.words);
  }
  else {
    mime_free(b->alloc, functions->words);
    *functions = old;
  }
  while (o->chunks) {
    Chunk *next = o->chunks->next;
    mime_free(b->alloc, o->chunks);
    o->chunks = next;
  }
  mime_free(b->alloc, o);
}
