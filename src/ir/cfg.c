#include "ir/cfg.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ast/ast.h"
#include "common/util.h"

/* ------------------------------------------------------------------ */
/* Small allocation and buffer helpers                                 */
/* ------------------------------------------------------------------ */

static bool cfg_fail(const char **err, const char *msg) {
    *err = msg;
    return false;
}

static bool cfg_calloc(size_t count, size_t size, void **out,
                       const char **err) {
    size_t bytes = 0;
    void *p;
    *out = NULL;
    if (count == 0) {
        return true;
    }
    if (util_mul_overflow(count, size, &bytes)) {
        return cfg_fail(err, "CFG/SSA allocation size overflow");
    }
    p = calloc(1, bytes);
    if (p == NULL) {
        return cfg_fail(err, "out of memory building CFG/SSA");
    }
    *out = p;
    return true;
}

static bool cfg_malloc(size_t count, size_t size, void **out,
                       const char **err) {
    size_t bytes = 0;
    void *p;
    *out = NULL;
    if (count == 0) {
        return true;
    }
    if (util_mul_overflow(count, size, &bytes)) {
        return cfg_fail(err, "CFG/SSA allocation size overflow");
    }
    p = malloc(bytes);
    if (p == NULL) {
        return cfg_fail(err, "out of memory building CFG/SSA");
    }
    *out = p;
    return true;
}

typedef struct CfgBuf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} CfgBuf;

static void cbuf_init(CfgBuf *b) {
    memset(b, 0, sizeof(*b));
}

static void cbuf_free(CfgBuf *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static void cbuf_reserve(CfgBuf *b, size_t extra) {
    size_t need = 0;
    size_t new_cap;
    char *tmp;
    if (b->failed) {
        return;
    }
    if (util_add_overflow(b->len, extra, &need) ||
        util_add_overflow(need, 1u, &need)) {
        b->failed = true;
        return;
    }
    if (need <= b->cap) {
        return;
    }
    new_cap = b->cap == 0 ? 4096u : b->cap;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = need;
            break;
        }
        new_cap *= 2u;
    }
    tmp = (char *)realloc(b->data, new_cap);
    if (tmp == NULL) {
        b->failed = true;
        return;
    }
    b->data = tmp;
    b->cap = new_cap;
}

static void cbuf_bytes(CfgBuf *b, const char *data, size_t len) {
    if (len == 0 || b->failed) {
        return;
    }
    cbuf_reserve(b, len);
    if (b->failed) {
        return;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
}

static void cbuf_str(CfgBuf *b, const char *s) {
    cbuf_bytes(b, s, strlen(s));
}

static void cbuf_fmt(CfgBuf *b, const char *fmt, ...)
    AEGIR_PRINTF_FMT(2, 3);

static void cbuf_fmt(CfgBuf *b, const char *fmt, ...) {
    char stack_buf[512];
    va_list ap;
    va_list ap2;
    int n;
    if (b->failed) {
        return;
    }
    va_start(ap, fmt);
    va_copy(ap2, ap);
    n = vsnprintf(stack_buf, sizeof(stack_buf), fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        b->failed = true;
        return;
    }
    if ((size_t)n < sizeof(stack_buf)) {
        va_end(ap2);
        cbuf_bytes(b, stack_buf, (size_t)n);
        return;
    }
    cbuf_reserve(b, (size_t)n);
    if (!b->failed) {
        (void)vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap2);
        b->len += (size_t)n;
    }
    va_end(ap2);
}

static bool cbuf_ok(const CfgBuf *b) {
    return !b->failed;
}

/* ------------------------------------------------------------------ */
/* CFG construction                                                    */
/* ------------------------------------------------------------------ */

static bool cfg_add_succ(IrCfgBlock *blk, uint32_t target, uint8_t kind,
                         uint32_t at_pc, const char **err) {
    uint32_t i;
    for (i = 0; i < blk->nsucc; i++) {
        if (blk->succ[i].target == target) {
            return true;
        }
    }
    if (blk->nsucc >= 2u) {
        return cfg_fail(err, "basic block has too many successors");
    }
    blk->succ[blk->nsucc].target = target;
    blk->succ[blk->nsucc].kind = kind;
    blk->succ[blk->nsucc].at_pc = at_pc;
    blk->nsucc++;
    return true;
}

static bool cfg_edge_is_jump(BcOp op) {
    return op == BC_JMP || op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE;
}

static bool cfg_edge_is_terminal(BcOp op) {
    return op == BC_RETURN_VALUE || op == BC_RETURN_VOID ||
           op == BC_TRAP_INTERNAL;
}

static bool cfg_dominates(const IrCfg *cfg, uint32_t header, uint32_t block) {
    if (header == block) {
        return true;
    }
    if (header >= cfg->nblocks || block >= cfg->nblocks ||
        !cfg->blocks[block].reachable || !cfg->blocks[header].reachable) {
        return false;
    }
    return cfg->dom_first[header] <= cfg->dom_first[block] &&
           cfg->dom_last[block] <= cfg->dom_last[header];
}

/* Number the dominator tree given by the blocks' idom fields. Blocks that do
 * not lead back to the entry keep IR_CFG_NO_BLOCK. */
static bool cfg_number_dominators(const IrCfg *cfg, uint32_t **out_first,
                                  uint32_t **out_last, const char **err) {
    uint32_t n = cfg->nblocks;
    uint32_t *first = NULL;
    uint32_t *last = NULL;
    uint32_t *child = NULL; /* first child of each block */
    uint32_t *next = NULL;  /* next sibling */
    uint32_t cur = 0;
    uint32_t count = 0;
    uint32_t b;
    if (!cfg_malloc(n, sizeof(uint32_t), (void **)&first, err) ||
        !cfg_malloc(n, sizeof(uint32_t), (void **)&last, err) ||
        !cfg_malloc(n, sizeof(uint32_t), (void **)&child, err) ||
        !cfg_malloc(n, sizeof(uint32_t), (void **)&next, err)) {
        free(first);
        free(last);
        free(child);
        free(next);
        return false;
    }
    for (b = 0; b < n; b++) {
        first[b] = IR_CFG_NO_BLOCK;
        last[b] = IR_CFG_NO_BLOCK;
        child[b] = IR_CFG_NO_BLOCK;
        next[b] = IR_CFG_NO_BLOCK;
    }
    for (b = n; b-- > 1u;) {
        uint32_t parent = cfg->blocks[b].idom;
        if (cfg->blocks[b].reachable && parent < n && parent != b) {
            next[b] = child[parent];
            child[parent] = b;
        }
    }
    first[0] = count++;
    for (;;) {
        uint32_t down = child[cur];
        if (down != IR_CFG_NO_BLOCK) {
            child[cur] = next[down];
            cur = down;
            first[cur] = count++;
        } else {
            last[cur] = count - 1u;
            if (cur == 0u) {
                break;
            }
            cur = cfg->blocks[cur].idom;
        }
    }
    free(child);
    free(next);
    *out_first = first;
    *out_last = last;
    return true;
}

/* Best label on the way from v to the root of its tree in the forest given by
 * anc, shortening that way. path is scratch space. */
static uint32_t cfg_dom_eval(uint32_t v, uint32_t *anc, uint32_t *label,
                             const uint32_t *semi, uint32_t *path) {
    uint32_t len = 0;
    if (anc[v] == IR_CFG_NO_BLOCK) {
        return label[v];
    }
    for (; anc[anc[v]] != IR_CFG_NO_BLOCK; v = anc[v]) {
        path[len++] = v;
    }
    while (len > 0) {
        uint32_t a = v;
        v = path[--len];
        if (semi[label[a]] < semi[label[v]]) {
            label[v] = label[a];
        }
        anc[v] = anc[a];
    }
    return label[v];
}

/* Immediate dominators by the algorithm of Lengauer and Tarjan, which stays
 * near linear for joins with many predecessors (large matches). order lists
 * the reachable blocks in depth-first preorder and parent the position of
 * each one's tree parent. */
static bool cfg_immediate_dominators(const IrCfg *cfg, const uint32_t *order,
                                     const uint32_t *parent, uint32_t *idom,
                                     const char **err) {
    uint32_t n = cfg->nrpo;
    size_t cells = 0;
    uint32_t *mem = NULL;
    uint32_t *num;
    uint32_t *semi;
    uint32_t *label;
    uint32_t *anc;
    uint32_t *path;
    uint32_t *bucket;
    uint32_t *next;
    uint32_t *dom;
    uint32_t i;
    if (util_mul_overflow((size_t)cfg->nblocks, 8u, &cells) ||
        !cfg_malloc(cells, sizeof(uint32_t), (void **)&mem, err)) {
        return *err != NULL ? false : cfg_fail(err, "CFG too large");
    }
    num = mem;
    semi = num + cfg->nblocks;
    label = semi + cfg->nblocks;
    anc = label + cfg->nblocks;
    path = anc + cfg->nblocks;
    bucket = path + cfg->nblocks;
    next = bucket + cfg->nblocks;
    dom = next + cfg->nblocks;
    for (i = 0; i < n; i++) {
        num[order[i]] = i;
        semi[i] = i;
        label[i] = i;
        anc[i] = IR_CFG_NO_BLOCK;
        bucket[i] = IR_CFG_NO_BLOCK;
    }
    dom[0] = 0;
    for (i = n; i-- > 1u;) {
        const IrCfgBlock *blk = &cfg->blocks[order[i]];
        uint32_t up = parent[i];
        uint32_t pi;
        uint32_t v;
        for (pi = 0; pi < blk->npreds; pi++) {
            uint32_t p = blk->preds[pi].target;
            uint32_t u;
            if (!cfg->blocks[p].reachable) {
                continue;
            }
            u = cfg_dom_eval(num[p], anc, label, semi, path);
            if (semi[u] < semi[i]) {
                semi[i] = semi[u];
            }
        }
        next[i] = bucket[semi[i]];
        bucket[semi[i]] = i;
        anc[i] = up;
        for (v = bucket[up]; v != IR_CFG_NO_BLOCK; v = next[v]) {
            uint32_t u = cfg_dom_eval(v, anc, label, semi, path);
            dom[v] = semi[u] < semi[v] ? u : up;
        }
        bucket[up] = IR_CFG_NO_BLOCK;
    }
    for (i = 1; i < n; i++) {
        if (dom[i] != semi[i]) {
            dom[i] = dom[dom[i]];
        }
        idom[order[i]] = order[dom[i]];
    }
    free(mem);
    return true;
}

typedef struct CfgBackedge {
    uint32_t header;
    uint32_t latch;
} CfgBackedge;

static int cfg_u32_cmp(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a;
    uint32_t y = *(const uint32_t *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

static int cfg_backedge_cmp(const void *a, const void *b) {
    const CfgBackedge *x = (const CfgBackedge *)a;
    const CfgBackedge *y = (const CfgBackedge *)b;
    if (x->header != y->header) {
        return x->header < y->header ? -1 : 1;
    }
    if (x->latch != y->latch) {
        return x->latch < y->latch ? -1 : 1;
    }
    return 0;
}

static bool cfg_build_loops(IrCfg *cfg, const char **err) {
    size_t cap = (size_t)cfg->nblocks * 2u;
    CfgBackedge *edges = NULL;
    size_t nedges = 0;
    uint32_t *all_latches = NULL;
    uint8_t *inbody = NULL;
    uint32_t *queue = NULL;
    size_t i;
    uint32_t b;
    uint32_t nloops = 0;
    bool ok = false;

    if (!cfg_calloc(cap, sizeof(CfgBackedge), (void **)&edges, err)) {
        return false;
    }
    for (b = 0; b < cfg->nblocks; b++) {
        uint32_t si;
        if (!cfg->blocks[b].reachable) {
            continue;
        }
        for (si = 0; si < cfg->blocks[b].nsucc; si++) {
            uint32_t target = cfg->blocks[b].succ[si].target;
            if (target >= cfg->nblocks ||
                !cfg->blocks[target].reachable) {
                continue;
            }
            if (cfg_dominates(cfg, target, b)) {
                if (nedges >= cap) {
                    (void)cfg_fail(err, "CFG backedges overflow");
                    goto done;
                }
                edges[nedges].header = target;
                edges[nedges].latch = b;
                nedges++;
            }
        }
    }
    if (nedges > 1u) {
        qsort(edges, nedges, sizeof(CfgBackedge), cfg_backedge_cmp);
    }
    /* Deduplicate (header, latch) pairs. */
    if (nedges > 1u) {
        size_t w = 0;
        for (i = 0; i < nedges; i++) {
            if (w == 0 || edges[i].header != edges[w - 1u].header ||
                edges[i].latch != edges[w - 1u].latch) {
                edges[w++] = edges[i];
            }
        }
        nedges = w;
    }
    for (i = 0; i < nedges; i++) {
        if (i == 0 || edges[i].header != edges[i - 1u].header) {
            nloops++;
        }
    }
    if (nloops > 0) {
        if (!cfg_calloc(nloops, sizeof(IrCfgLoop), (void **)&cfg->loops,
                        err)) {
            goto done;
        }
        cfg->nloops = nloops;
    }
    if (!cfg_calloc(cfg->nblocks, sizeof(uint32_t), (void **)&all_latches,
                    err) ||
        !cfg_calloc(cfg->nblocks, sizeof(uint8_t), (void **)&inbody, err) ||
        !cfg_calloc(cfg->nblocks, sizeof(uint32_t), (void **)&queue, err)) {
        goto done;
    }
    {
        size_t pos = 0;
        uint32_t li = 0;
        while (pos < nedges) {
            uint32_t header = edges[pos].header;
            size_t j = pos;
            uint32_t nlatches = 0;
            uint32_t tail = 0;
            uint32_t head = 0;
            uint32_t nb = 0;
            IrCfgLoop *loop = &cfg->loops[li];
            while (j < nedges && edges[j].header == header) {
                j++;
                nlatches++;
            }
            loop->header = header;
            loop->nlatches = nlatches;
            if (nlatches > 0) {
                if (!cfg_malloc(nlatches, sizeof(uint32_t),
                                (void **)&loop->latches, err)) {
                    goto done;
                }
                for (uint32_t k = 0; k < nlatches; k++) {
                    loop->latches[k] = edges[pos + (size_t)k].latch;
                }
            }
            inbody[header] = 1;
            for (uint32_t k = 0; k < nlatches; k++) {
                uint32_t latch = loop->latches[k];
                if (!inbody[latch]) {
                    inbody[latch] = 1;
                    queue[tail++] = latch;
                }
            }
            while (head < tail) {
                uint32_t x = queue[head++];
                uint32_t pi;
                for (pi = 0; pi < cfg->blocks[x].npreds; pi++) {
                    uint32_t p = cfg->blocks[x].preds[pi].target;
                    if (!cfg->blocks[p].reachable || inbody[p]) {
                        continue;
                    }
                    if (cfg_dominates(cfg, header, p)) {
                        inbody[p] = 1;
                        if (tail >= cfg->nblocks) {
                            (void)cfg_fail(err,
                                           "CFG natural loop body overflow");
                            goto done;
                        }
                        queue[tail++] = p;
                    }
                }
            }
            /* The queue holds the body without the header. */
            nb = tail + 1u;
            if (!cfg_malloc(nb, sizeof(uint32_t), (void **)&loop->body,
                            err)) {
                goto done;
            }
            loop->nbody = nb;
            loop->body[0] = header;
            inbody[header] = 0;
            for (uint32_t k = 0; k < tail; k++) {
                loop->body[k + 1u] = queue[k];
                inbody[queue[k]] = 0;
            }
            qsort(loop->body, nb, sizeof(uint32_t), cfg_u32_cmp);
            pos = j;
            li++;
        }
    }
    for (i = 0; i < cfg->nloops; i++) {
        IrCfgLoop *loop = &cfg->loops[i];
        uint32_t j;
        cfg->blocks[loop->header].is_loop_header = 1;
        for (j = 0; j < loop->nbody; j++) {
            uint32_t blk = loop->body[j];
            if (cfg->blocks[blk].loop_depth < UINT32_MAX) {
                cfg->blocks[blk].loop_depth++;
            }
        }
    }
    ok = true;
done:
    free(edges);
    free(all_latches);
    free(inbody);
    free(queue);
    return ok;
}

static bool cfg_construct(const BcModule *mod, const BcFunction *fn,
                          IrCfg *out, const char **err) {
    IrCfg cfg;
    uint8_t *leader = NULL;
    uint32_t *pc_block = NULL;
    uint32_t *stack_b = NULL;
    uint32_t *stack_i = NULL;
    uint32_t *post = NULL;
    uint32_t *order = NULL;
    uint32_t *parent = NULL;
    uint32_t *stack_n = NULL;
    uint32_t *pred_counts = NULL;
    uint32_t *idom = NULL;
    uint32_t len;
    uint32_t nb = 0;
    uint32_t b;
    uint32_t pc;
    bool ok = false;

    memset(out, 0, sizeof(*out));
    memset(&cfg, 0, sizeof(cfg));
    if (mod == NULL || fn == NULL) {
        return cfg_fail(err, "null module or function in CFG");
    }
    if (fn->code_len == 0 || fn->code == NULL) {
        return cfg_fail(err, "empty function in CFG");
    }
    if (fn->code_len > (uint32_t)INT32_MAX ||
        fn->local_count > (uint32_t)INT32_MAX) {
        return cfg_fail(err, "function too large for CFG");
    }
    if (fn->local_count > 0 && fn->local_types == NULL) {
        return cfg_fail(err, "missing local types in CFG");
    }
    for (b = 0; b < fn->local_count; b++) {
        if ((size_t)fn->local_types[b] >= (size_t)mod->ntypes) {
            return cfg_fail(err, "local type out of range in CFG");
        }
    }
    len = fn->code_len;
    if (!cfg_calloc(len, sizeof(uint8_t), (void **)&leader, err) ||
        !cfg_calloc(len, sizeof(uint32_t), (void **)&pc_block, err)) {
        goto done;
    }
    leader[0] = 1;
    for (pc = 0; pc < len; pc++) {
        const BcInstr *ins = &fn->code[pc];
        BcOp op = (BcOp)ins->op;
        if ((unsigned)op >= (unsigned)BC_OP_COUNT) {
            (void)cfg_fail(err, "unknown opcode in CFG");
            goto done;
        }
        if (cfg_edge_is_jump(op)) {
            if (ins->operand >= len) {
                (void)cfg_fail(err, "jump target out of range in CFG");
                goto done;
            }
            leader[ins->operand] = 1;
            if (pc + 1u < len) {
                leader[pc + 1u] = 1;
            }
        } else if (cfg_edge_is_terminal(op)) {
            if (pc + 1u < len) {
                leader[pc + 1u] = 1;
            }
        } else if (op == BC_LOAD || op == BC_STORE || op == BC_MAKE_REF) {
            if (ins->operand >= fn->local_count) {
                (void)cfg_fail(err, "local slot out of range in CFG");
                goto done;
            }
        }
    }
    for (pc = 0; pc < len; pc++) {
        if (leader[pc]) {
            nb++;
        }
    }
    if (nb == 0 || nb > len) {
        (void)cfg_fail(err, "invalid CFG block count");
        goto done;
    }
    if (!cfg_calloc(nb, sizeof(IrCfgBlock), (void **)&cfg.blocks, err)) {
        goto done;
    }
    cfg.nblocks = nb;
    {
        uint32_t cur = IR_CFG_NO_BLOCK;
        uint32_t next_id = 0;
        for (pc = 0; pc < len; pc++) {
            if (leader[pc]) {
                if (cur != IR_CFG_NO_BLOCK) {
                    cfg.blocks[cur].end_pc = pc - 1u;
                }
                cur = next_id++;
                cfg.blocks[cur].id = cur;
                cfg.blocks[cur].start_pc = pc;
                cfg.blocks[cur].idom = IR_CFG_NO_BLOCK;
                cfg.blocks[cur].rpo = IR_CFG_NO_BLOCK;
            }
            pc_block[pc] = cur;
        }
        cfg.blocks[cur].end_pc = len - 1u;
        if (next_id != nb) {
            (void)cfg_fail(err, "CFG block table mismatch");
            goto done;
        }
    }
    {
        BcOp last_op = (BcOp)fn->code[len - 1u].op;
        if (!cfg_edge_is_terminal(last_op)) {
            (void)cfg_fail(err, "function does not end with a terminator in CFG");
            goto done;
        }
    }
    for (b = 0; b < nb; b++) {
        IrCfgBlock *blk = &cfg.blocks[b];
        uint32_t last = blk->end_pc;
        const BcInstr *ins = &fn->code[last];
        BcOp op = (BcOp)ins->op;
        if (op == BC_JMP) {
            if (!cfg_add_succ(blk, pc_block[ins->operand], IR_CFG_EDGE_JUMP,
                              last, err)) {
                goto done;
            }
        } else if (op == BC_JMP_IF_FALSE || op == BC_JMP_IF_TRUE) {
            uint8_t kind = op == BC_JMP_IF_TRUE
                               ? (uint8_t)IR_CFG_EDGE_BRANCH_TRUE
                               : (uint8_t)IR_CFG_EDGE_BRANCH_FALSE;
            if (!cfg_add_succ(blk, pc_block[ins->operand], kind, last, err)) {
                goto done;
            }
            if (last + 1u < len) {
                if (!cfg_add_succ(blk, pc_block[last + 1u],
                                  IR_CFG_EDGE_FALLTHROUGH, last, err)) {
                    goto done;
                }
            }
        } else if (cfg_edge_is_terminal(op)) {
            /* no successors */
        } else {
            if (last + 1u >= len) {
                (void)cfg_fail(err, "fallthrough past end of function in CFG");
                goto done;
            }
            if (!cfg_add_succ(blk, pc_block[last + 1u],
                              IR_CFG_EDGE_FALLTHROUGH, last, err)) {
                goto done;
            }
        }
    }
    if (!cfg_calloc(nb, sizeof(uint32_t), (void **)&pred_counts, err)) {
        goto done;
    }
    for (b = 0; b < nb; b++) {
        uint32_t si;
        for (si = 0; si < cfg.blocks[b].nsucc; si++) {
            uint32_t target = cfg.blocks[b].succ[si].target;
            if (target >= nb) {
                (void)cfg_fail(err, "CFG successor out of range");
                goto done;
            }
            pred_counts[target]++;
        }
    }
    for (b = 0; b < nb; b++) {
        if (pred_counts[b] > 0) {
            if (!cfg_calloc(pred_counts[b], sizeof(IrCfgEdge),
                            (void **)&cfg.blocks[b].preds, err)) {
                goto done;
            }
        }
        cfg.blocks[b].npreds = 0;
    }
    for (b = 0; b < nb; b++) {
        uint32_t si;
        for (si = 0; si < cfg.blocks[b].nsucc; si++) {
            IrCfgEdge e = cfg.blocks[b].succ[si];
            IrCfgBlock *tgt = &cfg.blocks[e.target];
            if (tgt->npreds >= pred_counts[e.target]) {
                (void)cfg_fail(err, "CFG predecessor table overflow");
                goto done;
            }
            tgt->preds[tgt->npreds].target = b;
            tgt->preds[tgt->npreds].kind = e.kind;
            tgt->preds[tgt->npreds].at_pc = e.at_pc;
            tgt->npreds++;
        }
    }
    /* Reachability and deterministic reverse postorder. */
    if (!cfg_calloc(nb, sizeof(uint32_t), (void **)&stack_b, err) ||
        !cfg_calloc(nb, sizeof(uint32_t), (void **)&stack_i, err) ||
        !cfg_calloc(nb, sizeof(uint32_t), (void **)&post, err) ||
        !cfg_calloc(nb, sizeof(uint32_t), (void **)&order, err) ||
        !cfg_calloc(nb, sizeof(uint32_t), (void **)&parent, err) ||
        !cfg_calloc(nb, sizeof(uint32_t), (void **)&stack_n, err)) {
        goto done;
    }
    {
        uint8_t *reach = (uint8_t *)calloc((size_t)nb, sizeof(uint8_t));
        uint32_t sp = 0;
        uint32_t npost = 0;
        uint32_t npre = 0;
        uint32_t k;
        if (reach == NULL) {
            (void)cfg_fail(err, "out of memory building CFG");
            goto done;
        }
        reach[0] = 1;
        stack_b[0] = 0;
        stack_i[0] = 0;
        sp = 1;
        npre = 1; /* order[0] is the entry, block 0 */
        while (sp > 0) {
            uint32_t cur = stack_b[sp - 1u];
            uint32_t idx = stack_i[sp - 1u];
            if (idx < cfg.blocks[cur].nsucc) {
                uint32_t target = cfg.blocks[cur].succ[idx].target;
                stack_i[sp - 1u] = idx + 1u;
                if (!reach[target]) {
                    reach[target] = 1;
                    order[npre] = target;
                    parent[npre] = stack_n[sp - 1u];
                    stack_n[sp] = npre++;
                    stack_b[sp] = target;
                    stack_i[sp] = 0;
                    sp++;
                }
            } else {
                post[npost++] = cur;
                sp--;
            }
        }
        for (b = 0; b < nb; b++) {
            cfg.blocks[b].reachable = reach[b] != 0 ? 1u : 0u;
        }
        if (!cfg_malloc(npost, sizeof(uint32_t),
                        (void **)&cfg.rpo_blocks, err)) {
            free(reach);
            goto done;
        }
        cfg.nrpo = npost;
        for (k = 0; k < npost; k++) {
            uint32_t blk = post[npost - 1u - k];
            cfg.rpo_blocks[k] = blk;
            cfg.blocks[blk].rpo = k;
        }
        if (!cfg_calloc(nb, sizeof(uint32_t), (void **)&idom, err)) {
            free(reach);
            goto done;
        }
        free(reach);
    }
    for (b = 0; b < nb; b++) {
        idom[b] = IR_CFG_NO_BLOCK;
    }
    idom[0] = 0;
    if (!cfg_immediate_dominators(&cfg, order, parent, idom, err)) {
        goto done;
    }
    for (b = 0; b < nb; b++) {
        if (cfg.blocks[b].reachable) {
            if (idom[b] == IR_CFG_NO_BLOCK) {
                (void)cfg_fail(err, "missing immediate dominator");
                goto done;
            }
            cfg.blocks[b].idom = idom[b];
        } else {
            cfg.blocks[b].idom = IR_CFG_NO_BLOCK;
        }
    }
    if (!cfg_number_dominators(&cfg, &cfg.dom_first, &cfg.dom_last, err) ||
        !cfg_build_loops(&cfg, err)) {
        goto done;
    }
    cfg.code_len = len;
    cfg.pc_block = pc_block;
    pc_block = NULL;
    out->code_len = cfg.code_len;
    out->nblocks = cfg.nblocks;
    out->blocks = cfg.blocks;
    cfg.blocks = NULL;
    out->pc_block = cfg.pc_block;
    cfg.pc_block = NULL;
    out->rpo_blocks = cfg.rpo_blocks;
    cfg.rpo_blocks = NULL;
    out->nrpo = cfg.nrpo;
    out->loops = cfg.loops;
    cfg.loops = NULL;
    out->nloops = cfg.nloops;
    out->dom_first = cfg.dom_first;
    cfg.dom_first = NULL;
    out->dom_last = cfg.dom_last;
    cfg.dom_last = NULL;
    ok = true;
done:
    free(leader);
    free(pc_block);
    free(stack_b);
    free(stack_i);
    free(post);
    free(order);
    free(parent);
    free(stack_n);
    free(pred_counts);
    free(idom);
    ir_cfg_destroy(&cfg);
    if (!ok) {
        ir_cfg_destroy(out);
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* SSA construction over scalar-copy locals                            */
/* ------------------------------------------------------------------ */

static bool cfg_scalar_type(const BcModule *mod, TypeId tid) {
    TypeKind k;
    if ((size_t)tid >= (size_t)mod->ntypes) {
        return false;
    }
    k = (TypeKind)mod->types[tid].kind;
    return k == TY_BOOL || k == TY_I32 || k == TY_I64 || k == TY_U32 ||
           k == TY_U64 || k == TY_F32 || k == TY_F64 || k == TY_STR;
}

static bool cfg_push_matches_type(TypeId tid, BcOp op) {
    if (op == BC_PUSH_BOOL) return tid == (TypeId)TID_BOOL;
    if (op == BC_PUSH_I32) return tid == (TypeId)TID_I32;
    if (op == BC_PUSH_I64) return tid == (TypeId)TID_I64;
    if (op == BC_PUSH_U32) return tid == (TypeId)TID_U32;
    if (op == BC_PUSH_U64) return tid == (TypeId)TID_U64;
    if (op == BC_PUSH_F32) return tid == (TypeId)TID_F32;
    if (op == BC_PUSH_F64) return tid == (TypeId)TID_F64;
    if (op == BC_PUSH_STR) return tid == (TypeId)TID_STR;
    return false;
}

typedef struct VersionVec {
    IrSsaVersion *items;
    uint32_t len;
    uint32_t cap;
} VersionVec;

static bool vervec_add(VersionVec *vv, const IrSsaVersion *src,
                       uint32_t *out_id, const char **err) {
    IrSsaVersion *tmp;
    uint32_t new_cap;
    size_t bytes = 0;
    if (vv->len == UINT32_MAX) {
        return cfg_fail(err, "SSA version table overflow");
    }
    if (vv->len >= vv->cap) {
        new_cap = vv->cap == 0 ? 32u : vv->cap;
        while (new_cap <= vv->len) {
            if (new_cap > UINT32_MAX / 2u) {
                new_cap = vv->len + 1u;
                break;
            }
            new_cap *= 2u;
        }
        if (util_mul_overflow((size_t)new_cap, sizeof(IrSsaVersion),
                              &bytes)) {
            return cfg_fail(err, "SSA version table overflow");
        }
        tmp = (IrSsaVersion *)realloc(vv->items, bytes);
        if (tmp == NULL) {
            return cfg_fail(err, "out of memory building SSA");
        }
        vv->items = tmp;
        vv->cap = new_cap;
    }
    vv->items[vv->len] = *src;
    vv->items[vv->len].id = vv->len + 1u;
    vv->items[vv->len].use_count = 0;
    *out_id = vv->len + 1u;
    vv->len++;
    return true;
}

typedef struct SsaBuild {
    const BcModule *mod;
    const BcFunction *fn;
    const IrCfg *cfg;
    IrSsa *ssa;
    uint32_t nloc;
    uint32_t ne;
    const uint32_t *slots;
    const uint32_t *slot_index;
    uint32_t *cur_top;
    uint32_t *chg_slots;
    uint32_t *chg_prev;
    size_t chg_len;
    size_t chg_cap;
    VersionVec *vv;
} SsaBuild;

static bool ssa_chg_push(SsaBuild *sb, uint32_t slot_idx, uint32_t prev,
                         const char **err) {
    if (sb->chg_len >= sb->chg_cap) {
        return cfg_fail(err, "SSA stack change log overflow");
    }
    sb->chg_slots[sb->chg_len] = slot_idx;
    sb->chg_prev[sb->chg_len] = prev;
    sb->chg_len++;
    return true;
}

static void ssa_undo(SsaBuild *sb, size_t log_start) {
    while (sb->chg_len > log_start) {
        uint32_t slot_idx;
        sb->chg_len--;
        slot_idx = sb->chg_slots[sb->chg_len];
        sb->cur_top[slot_idx] = sb->chg_prev[sb->chg_len];
    }
}

static bool ssa_enter_block(SsaBuild *sb, uint32_t b, size_t *out_log_start,
                            const char **err) {
    const IrCfgBlock *blk = &sb->cfg->blocks[b];
    IrSsaBlock *sbk = &sb->ssa->blocks[b];
    uint32_t i;
    uint32_t pc;
    *out_log_start = sb->chg_len;
    for (i = 0; i < sbk->nphis; i++) {
        IrSsaPhi *phi = &sbk->phis[i];
        uint32_t ei = sb->slot_index[phi->slot];
        if (ei >= sb->ne) {
            return cfg_fail(err, "invalid SSA phi slot");
        }
        if (!ssa_chg_push(sb, ei, sb->cur_top[ei], err)) {
            return false;
        }
        sb->cur_top[ei] = phi->version;
    }
    for (i = 0; i < sb->ne; i++) {
        if (sb->cur_top[i] == 0u) {
            return cfg_fail(err, "unassigned SSA entry version");
        }
        sbk->entry_vers[i] = sb->cur_top[i];
    }
    for (pc = blk->start_pc; pc <= blk->end_pc; pc++) {
        const BcInstr *ins = &sb->fn->code[pc];
        BcOp op = (BcOp)ins->op;
        if (op == BC_LOAD) {
            uint32_t ei = sb->slot_index[ins->operand];
            if (ei < sb->ne) {
                if (sb->cur_top[ei] == 0u) {
                    return cfg_fail(err, "unassigned SSA load version");
                }
                sb->ssa->instrs[pc].use_version = sb->cur_top[ei];
            }
        } else if (op == BC_STORE) {
            uint32_t ei = sb->slot_index[ins->operand];
            if (ei < sb->ne) {
                IrSsaVersion nv;
                uint32_t id = 0;
                memset(&nv, 0, sizeof(nv));
                nv.slot = ins->operand;
                nv.block = b;
                nv.pc = pc;
                if (pc > blk->start_pc) {
                    const BcInstr *prev = &sb->fn->code[pc - 1u];
                    BcOp prev_op = (BcOp)prev->op;
                    if (cfg_push_matches_type(
                            sb->fn->local_types[ins->operand], prev_op)) {
                        nv.const_valid = 1;
                        nv.const_op = (uint8_t)prev_op;
                        nv.const_operand = prev->operand;
                        nv.const_imm = prev->imm;
                    } else if (prev_op == BC_LOAD &&
                               prev->operand < sb->nloc) {
                        uint32_t src_ei = sb->slot_index[prev->operand];
                        if (src_ei < sb->ne) {
                            uint32_t sv = sb->ssa->instrs[pc - 1u].use_version;
                            if (sv != 0u) {
                                nv.copy_valid = 1;
                                nv.copy_src_slot = prev->operand;
                                nv.copy_src_version = sv;
                            }
                        }
                    }
                }
                if (!vervec_add(sb->vv, &nv, &id, err)) {
                    return false;
                }
                sb->ssa->instrs[pc].def_version = id;
                if (!ssa_chg_push(sb, ei, sb->cur_top[ei], err)) {
                    return false;
                }
                sb->cur_top[ei] = id;
            }
        }
    }
    for (i = 0; i < sb->ne; i++) {
        if (sb->cur_top[i] == 0u) {
            return cfg_fail(err, "unassigned SSA exit version");
        }
        sbk->exit_vers[i] = sb->cur_top[i];
    }
    /* Fill successor phi operands from this block's exit versions. */
    {
        uint32_t si;
        for (si = 0; si < blk->nsucc; si++) {
            uint32_t s = blk->succ[si].target;
            const IrCfgBlock *sblk = &sb->cfg->blocks[s];
            IrSsaBlock *ssbk = &sb->ssa->blocks[s];
            uint32_t pos = 0;
            uint32_t pi;
            bool found = false;
            if (!sblk->reachable || ssbk->nphis == 0u) {
                continue;
            }
            for (pi = 0; pi < sblk->npreds; pi++) {
                uint32_t p = sblk->preds[pi].target;
                if (!sb->cfg->blocks[p].reachable) {
                    continue;
                }
                if (p == b) {
                    found = true;
                    break;
                }
                pos++;
            }
            if (!found) {
                return cfg_fail(err, "missing predecessor for SSA phi edge");
            }
            for (i = 0; i < ssbk->nphis; i++) {
                IrSsaPhi *phi = &ssbk->phis[i];
                uint32_t ei = sb->slot_index[phi->slot];
                if (pos >= phi->nincoming) {
                    return cfg_fail(err, "SSA phi incoming overflow");
                }
                phi->incoming[pos] = sbk->exit_vers[ei];
            }
        }
    }
    return true;
}

typedef struct SsaFrame {
    uint32_t block;
    uint32_t next_child;
    size_t log_start;
} SsaFrame;

static bool ssa_construct(const BcModule *mod, const BcFunction *fn,
                          const IrCfg *cfg, IrSsa *out, const char **err) {
    uint32_t nloc = fn->local_count;
    uint32_t ne = 0;
    uint32_t b;
    uint32_t pc;
    uint32_t *slot_index = NULL;
    uint32_t *slots = NULL;
    uint8_t *escaped = NULL;
    uint8_t *has_def = NULL;
    uint8_t *has_phi = NULL;
    uint8_t *in_work = NULL;
    uint64_t *df = NULL;
    uint32_t *work = NULL;
    uint32_t *entry_ver = NULL;
    uint32_t *cur_top = NULL;
    uint32_t *child_count = NULL;
    uint32_t *child_off = NULL;
    uint32_t *child_cur = NULL;
    uint32_t *child_list = NULL;
    SsaFrame *frames = NULL;
    SsaBuild sb;
    VersionVec vv;
    size_t cells = 0;
    size_t words = 0;
    size_t max_changes = 0;
    bool ok = false;

    memset(out, 0, sizeof(*out));
    memset(&sb, 0, sizeof(sb));
    memset(&vv, 0, sizeof(vv));
    if ((size_t)cfg->nblocks > (size_t)IR_SSA_MAX_BLOCKS ||
        (size_t)nloc > (size_t)IR_SSA_MAX_LOCALS ||
        (size_t)cfg->code_len > (size_t)IR_SSA_MAX_CODE) {
        return true; /* SSA unavailable within bounded analysis limits */
    }
    if (cfg->nblocks > 0 && cfg->blocks[0].npreds > 0u) {
        return true; /* entry with incoming edges is not a canonical SSA root */
    }
    if (util_mul_overflow((size_t)cfg->nblocks, (size_t)nloc, &cells) ||
        cells > (size_t)IR_SSA_MAX_CELLS) {
        return true;
    }
    if (nloc > 0) {
        if (!cfg_calloc(nloc, sizeof(uint32_t), (void **)&slot_index, err)) {
            return false;
        }
        for (uint32_t i = 0; i < nloc; i++) {
            slot_index[i] = UINT32_MAX;
        }
        if (!cfg_calloc(nloc, sizeof(uint8_t), (void **)&escaped, err) ||
            !cfg_calloc(nloc, sizeof(uint32_t), (void **)&slots, err)) {
            goto done;
        }
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        const BcInstr *ins = &fn->code[pc];
        if ((BcOp)ins->op == BC_MAKE_REF && ins->operand < nloc) {
            escaped[ins->operand] = 1;
        }
    }
    for (uint32_t slot = 0; slot < nloc; slot++) {
        if (escaped[slot]) {
            continue;
        }
        if (!cfg_scalar_type(mod, fn->local_types[slot])) {
            continue;
        }
        slots[ne] = slot;
        slot_index[slot] = ne;
        ne++;
    }
    out->available = 1;
    out->nloc = nloc;
    out->neligible = ne;
    out->slot_index = slot_index;
    slot_index = NULL;
    if (ne > 0) {
        out->slots = slots;
        slots = NULL;
    }
    out->nblocks = cfg->nblocks;
    if (fn->code_len > 0) {
        if (!cfg_calloc(fn->code_len, sizeof(IrSsaInstr),
                        (void **)&out->instrs, err)) {
            goto done;
        }
    }
    if (cfg->nblocks > 0 && ne > 0) {
        if (!cfg_calloc(cfg->nblocks, sizeof(IrSsaBlock),
                        (void **)&out->blocks, err)) {
            goto done;
        }
        for (b = 0; b < cfg->nblocks; b++) {
            out->blocks[b].block = b;
            if (!cfg_calloc(ne, sizeof(uint32_t),
                            (void **)&out->blocks[b].entry_vers, err) ||
                !cfg_calloc(ne, sizeof(uint32_t),
                            (void **)&out->blocks[b].exit_vers, err)) {
                goto done;
            }
        }
    } else if (cfg->nblocks > 0) {
        if (!cfg_calloc(cfg->nblocks, sizeof(IrSsaBlock),
                        (void **)&out->blocks, err)) {
            goto done;
        }
        for (b = 0; b < cfg->nblocks; b++) {
            out->blocks[b].block = b;
        }
    }
    if (ne == 0 || cfg->nblocks == 0) {
        ok = true;
        goto done;
    }
    if (!cfg_calloc(cells, sizeof(uint8_t), (void **)&has_def, err) ||
        !cfg_calloc(cells, sizeof(uint8_t), (void **)&has_phi, err)) {
        goto done;
    }
    for (b = 0; b < cfg->nblocks; b++) {
        const IrCfgBlock *blk = &cfg->blocks[b];
        if (!blk->reachable) {
            continue;
        }
        for (pc = blk->start_pc; pc <= blk->end_pc; pc++) {
            const BcInstr *ins = &fn->code[pc];
            if ((BcOp)ins->op == BC_STORE &&
                ins->operand < nloc) {
                uint32_t ei = out->slot_index[ins->operand];
                if (ei < ne) {
                    has_def[(size_t)b * ne + ei] = 1;
                }
            }
        }
    }
    words = ((size_t)cfg->nblocks + 63u) / 64u;
    if (!cfg_calloc((size_t)cfg->nblocks * words, sizeof(uint64_t),
                    (void **)&df, err)) {
        goto done;
    }
    for (b = 1u; b < cfg->nblocks; b++) {
        const IrCfgBlock *blk = &cfg->blocks[b];
        uint32_t reach_preds = 0;
        uint32_t pi;
        if (!blk->reachable) {
            continue;
        }
        for (pi = 0; pi < blk->npreds; pi++) {
            if (cfg->blocks[blk->preds[pi].target].reachable) {
                reach_preds++;
            }
        }
        if (reach_preds < 2u) {
            continue;
        }
        for (pi = 0; pi < blk->npreds; pi++) {
            uint32_t p = blk->preds[pi].target;
            uint32_t runner;
            uint32_t guard = 0;
            if (!cfg->blocks[p].reachable) {
                continue;
            }
            runner = p;
            while (runner != blk->idom) {
                if (runner == IR_CFG_NO_BLOCK || runner >= cfg->nblocks) {
                    (void)cfg_fail(err, "invalid dominator frontier walk");
                    goto done;
                }
                if (guard++ > cfg->nblocks + 1u) {
                    (void)cfg_fail(err, "dominator frontier cycle");
                    goto done;
                }
                if ((df[(size_t)runner * words + (size_t)(b / 64u)] >>
                     (b % 64u) & 1u) != 0u) {
                    break; /* another predecessor marked the way up */
                }
                df[(size_t)runner * words + (size_t)(b / 64u)] |=
                    UINT64_C(1) << (b % 64u);
                if (runner == 0u) {
                    (void)cfg_fail(err, "invalid dominator frontier root");
                    goto done;
                }
                runner = cfg->blocks[runner].idom;
            }
        }
    }
    if (!cfg_calloc(cfg->nblocks, sizeof(uint32_t), (void **)&work, err) ||
        !cfg_calloc(cfg->nblocks, sizeof(uint8_t), (void **)&in_work, err)) {
        goto done;
    }
    for (uint32_t ei = 0; ei < ne; ei++) {
        uint32_t head = 0;
        uint32_t tail = 0;
        memset(in_work, 0, (size_t)cfg->nblocks);
        for (b = 0; b < cfg->nblocks; b++) {
            if (!cfg->blocks[b].reachable) {
                continue;
            }
            if (has_def[(size_t)b * ne + ei]) {
                in_work[b] = 1;
                work[tail++] = b;
            }
        }
        while (head < tail) {
            uint32_t x = work[head++];
            size_t w;
            in_work[x] = 0;
            for (w = 0; w < words; w++) {
                uint64_t bits = df[(size_t)x * words + w];
                while (bits != 0u) {
                    unsigned bit = (unsigned)__builtin_ctzll(bits);
                    uint32_t y = (uint32_t)(w * 64u + (size_t)bit);
                    bits &= bits - 1u;
                    if (y >= cfg->nblocks) {
                        continue;
                    }
                    if (has_phi[(size_t)y * ne + ei]) {
                        continue;
                    }
                    has_phi[(size_t)y * ne + ei] = 1;
                    if (!has_def[(size_t)y * ne + ei] && !in_work[y]) {
                        if (tail >= cfg->nblocks) {
                            (void)cfg_fail(err, "phi worklist overflow");
                            goto done;
                        }
                        in_work[y] = 1;
                        work[tail++] = y;
                    }
                }
            }
        }
    }
    if (!cfg_calloc(ne, sizeof(uint32_t), (void **)&entry_ver, err) ||
        !cfg_calloc(ne, sizeof(uint32_t), (void **)&cur_top, err)) {
        goto done;
    }
    for (uint32_t ei = 0; ei < ne; ei++) {
        IrSsaVersion nv;
        uint32_t id = 0;
        memset(&nv, 0, sizeof(nv));
        nv.slot = out->slots[ei];
        nv.block = 0;
        nv.pc = UINT32_MAX;
        nv.is_entry = 1;
        nv.is_param = out->slots[ei] < fn->nparams ? 1u : 0u;
        if (!vervec_add(&vv, &nv, &id, err)) {
            goto done;
        }
        entry_ver[ei] = id;
        cur_top[ei] = id;
    }
    for (b = 0; b < cfg->nblocks; b++) {
        uint32_t nphis = 0;
        uint32_t ord = 0;
        if (!cfg->blocks[b].reachable) {
            continue;
        }
        for (uint32_t ei = 0; ei < ne; ei++) {
            if (has_phi[(size_t)b * ne + ei]) {
                nphis++;
            }
        }
        out->blocks[b].nphis = nphis;
        if (nphis > 0) {
            if (!cfg_calloc(nphis, sizeof(IrSsaPhi),
                            (void **)&out->blocks[b].phis, err)) {
                goto done;
            }
            for (uint32_t ei = 0; ei < ne; ei++) {
                IrSsaPhi *phi;
                IrSsaVersion nv;
                uint32_t id = 0;
                uint32_t reach_preds = 0;
                if (!has_phi[(size_t)b * ne + ei]) {
                    continue;
                }
                memset(&nv, 0, sizeof(nv));
                nv.slot = out->slots[ei];
                nv.block = b;
                nv.pc = cfg->blocks[b].start_pc;
                nv.is_phi = 1;
                if (!vervec_add(&vv, &nv, &id, err)) {
                    goto done;
                }
                phi = &out->blocks[b].phis[ord++];
                phi->slot = out->slots[ei];
                phi->version = id;
                for (uint32_t pi = 0; pi < cfg->blocks[b].npreds; pi++) {
                    if (cfg->blocks[cfg->blocks[b].preds[pi].target]
                            .reachable) {
                        reach_preds++;
                    }
                }
                phi->nincoming = reach_preds;
                if (reach_preds > 0) {
                    if (!cfg_calloc(reach_preds, sizeof(uint32_t),
                                    (void **)&phi->incoming, err)) {
                        goto done;
                    }
                }
            }
        }
    }
    if (!cfg_calloc(cfg->nblocks, sizeof(uint32_t),
                    (void **)&child_count, err) ||
        !cfg_calloc((size_t)cfg->nblocks + 1u, sizeof(uint32_t),
                    (void **)&child_off, err) ||
        !cfg_calloc(cfg->nblocks, sizeof(uint32_t),
                    (void **)&child_cur, err)) {
        goto done;
    }
    for (b = 1u; b < cfg->nblocks; b++) {
        uint32_t parent;
        if (!cfg->blocks[b].reachable) {
            continue;
        }
        parent = cfg->blocks[b].idom;
        if (parent >= cfg->nblocks || !cfg->blocks[parent].reachable) {
            (void)cfg_fail(err, "invalid dominator parent in SSA");
            goto done;
        }
        child_count[parent]++;
    }
    for (b = 0; b < cfg->nblocks; b++) {
        child_off[b + 1u] = child_off[b] + child_count[b];
    }
    if (child_off[cfg->nblocks] > 0) {
        if (!cfg_calloc(child_off[cfg->nblocks], sizeof(uint32_t),
                        (void **)&child_list, err)) {
            goto done;
        }
    }
    for (b = 0; b < cfg->nblocks; b++) {
        child_cur[b] = child_off[b];
    }
    for (b = 1u; b < cfg->nblocks; b++) {
        uint32_t parent;
        if (!cfg->blocks[b].reachable) {
            continue;
        }
        parent = cfg->blocks[b].idom;
        child_list[child_cur[parent]++] = b;
    }
    if (util_add_overflow(cells, (size_t)cfg->code_len, &max_changes) ||
        (max_changes > 0 &&
         !cfg_calloc(max_changes, sizeof(uint32_t),
                     (void **)&sb.chg_slots, err)) ||
        (max_changes > 0 &&
         !cfg_calloc(max_changes, sizeof(uint32_t),
                     (void **)&sb.chg_prev, err))) {
        goto done;
    }
    if (!cfg_calloc((size_t)cfg->nblocks, sizeof(SsaFrame),
                    (void **)&frames, err)) {
        goto done;
    }
    sb.mod = mod;
    sb.fn = fn;
    sb.cfg = cfg;
    sb.ssa = out;
    sb.nloc = nloc;
    sb.ne = ne;
    sb.slots = out->slots;
    sb.slot_index = out->slot_index;
    sb.cur_top = cur_top;
    sb.chg_cap = max_changes;
    sb.vv = &vv;
    {
        uint32_t sp = 0;
        size_t log_start = 0;
        if (!ssa_enter_block(&sb, 0, &log_start, err)) {
            goto done;
        }
        frames[0].block = 0;
        frames[0].next_child = 0;
        frames[0].log_start = log_start;
        sp = 1;
        while (sp > 0) {
            SsaFrame *f = &frames[sp - 1u];
            uint32_t bcur = f->block;
            if (f->next_child < child_count[bcur]) {
                uint32_t child =
                    child_list[child_off[bcur] + f->next_child];
                size_t child_log = 0;
                f->next_child++;
                if (!ssa_enter_block(&sb, child, &child_log, err)) {
                    goto done;
                }
                if (sp >= cfg->nblocks) {
                    (void)cfg_fail(err, "dominator traversal overflow");
                    goto done;
                }
                frames[sp].block = child;
                frames[sp].next_child = 0;
                frames[sp].log_start = child_log;
                sp++;
            } else {
                ssa_undo(&sb, f->log_start);
                sp--;
            }
        }
    }
    out->versions = vv.items;
    out->nversions = vv.len;
    vv.items = NULL;
    vv.len = 0;
    vv.cap = 0;
    for (uint32_t v = 0; v < out->nversions; v++) {
        out->versions[v].use_count = 0;
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        uint32_t uv = out->instrs[pc].use_version;
        if (uv == 0u) {
            continue;
        }
        if (uv > out->nversions) {
            (void)cfg_fail(err, "SSA instruction use version out of range");
            goto done;
        }
        if (out->versions[uv - 1u].use_count == UINT32_MAX) {
            (void)cfg_fail(err, "SSA use count overflow");
            goto done;
        }
        out->versions[uv - 1u].use_count++;
    }
    for (b = 0; b < cfg->nblocks; b++) {
        IrSsaBlock *sbk = &out->blocks[b];
        uint32_t i;
        for (i = 0; i < sbk->nphis; i++) {
            IrSsaPhi *phi = &sbk->phis[i];
            uint32_t j;
            for (j = 0; j < phi->nincoming; j++) {
                uint32_t v = phi->incoming[j];
                if (v == 0u || v > out->nversions) {
                    (void)cfg_fail(err, "unfilled SSA phi incoming");
                    goto done;
                }
                if (out->versions[v - 1u].use_count == UINT32_MAX) {
                    (void)cfg_fail(err, "SSA use count overflow");
                    goto done;
                }
                out->versions[v - 1u].use_count++;
            }
        }
    }
    ok = true;
done:
    free(slot_index);
    free(slots);
    free(escaped);
    free(has_def);
    free(has_phi);
    free(in_work);
    free(df);
    free(work);
    free(entry_ver);
    free(cur_top);
    free(child_count);
    free(child_off);
    free(child_cur);
    free(child_list);
    free(frames);
    free(sb.chg_slots);
    free(sb.chg_prev);
    free(vv.items);
    if (!ok) {
        ir_ssa_destroy(out);
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* Immediate cleanup                                                   */
/* ------------------------------------------------------------------ */

void ir_cfg_destroy(IrCfg *cfg) {
    uint32_t i;
    if (cfg == NULL) {
        return;
    }
    for (i = 0; i < cfg->nblocks; i++) {
        free(cfg->blocks != NULL ? cfg->blocks[i].preds : NULL);
    }
    for (i = 0; i < cfg->nloops; i++) {
        free(cfg->loops != NULL ? cfg->loops[i].latches : NULL);
        free(cfg->loops != NULL ? cfg->loops[i].body : NULL);
    }
    free(cfg->blocks);
    free(cfg->pc_block);
    free(cfg->rpo_blocks);
    free(cfg->loops);
    free(cfg->dom_first);
    free(cfg->dom_last);
    memset(cfg, 0, sizeof(*cfg));
}

void ir_ssa_destroy(IrSsa *ssa) {
    uint32_t i;
    if (ssa == NULL) {
        return;
    }
    for (i = 0; i < ssa->nblocks; i++) {
        uint32_t j;
        IrSsaBlock *blk = ssa->blocks != NULL ? &ssa->blocks[i] : NULL;
        if (blk == NULL) {
            continue;
        }
        for (j = 0; j < blk->nphis; j++) {
            free(blk->phis != NULL ? blk->phis[j].incoming : NULL);
        }
        free(blk->phis);
        free(blk->entry_vers);
        free(blk->exit_vers);
    }
    free(ssa->slots);
    free(ssa->slot_index);
    free(ssa->blocks);
    free(ssa->versions);
    free(ssa->instrs);
    memset(ssa, 0, sizeof(*ssa));
}

/* ------------------------------------------------------------------ */
/* Structural validation                                               */
/* ------------------------------------------------------------------ */

static bool cfg_edge_present(const IrCfgBlock *blk, uint32_t target,
                             uint8_t kind, uint32_t at_pc) {
    uint32_t i;
    for (i = 0; i < blk->nsucc; i++) {
        if (blk->succ[i].target == target && blk->succ[i].kind == kind &&
            blk->succ[i].at_pc == at_pc) {
            return true;
        }
    }
    return false;
}

/* Position of source in a predecessor list sorted by source, or npreds. */
static uint32_t cfg_pred_find(const IrCfgBlock *blk, uint32_t source) {
    uint32_t lo = 0;
    uint32_t hi = blk->npreds;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (blk->preds[mid].target < source) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo < blk->npreds && blk->preds[lo].target == source ? lo
                                                               : blk->npreds;
}

static bool cfg_pred_present(const IrCfgBlock *blk, uint32_t source,
                             uint8_t kind, uint32_t at_pc) {
    uint32_t i = cfg_pred_find(blk, source);
    return i < blk->npreds && blk->preds[i].kind == kind &&
           blk->preds[i].at_pc == at_pc;
}

static bool cfg_u32_sorted_contains(const uint32_t *arr, uint32_t count,
                                    uint32_t value) {
    uint32_t lo = 0;
    uint32_t hi = count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (arr[mid] == value) {
            return true;
        }
        if (arr[mid] < value) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return false;
}

/* dom_first and dom_last are numbered afresh from the idom fields. */
static bool cfg_validate_table(const BcModule *mod, const BcFunction *fn,
                               const IrCfg *cfg, const uint32_t *dom_first,
                               const uint32_t *dom_last, const char **err) {
    uint32_t b;
    uint32_t pc;
    uint32_t prev_end = UINT32_MAX;
    uint32_t reachable_count = 0;
    uint8_t *reach = NULL;
    uint32_t *queue = NULL;
    uint32_t qhead = 0;
    uint32_t qtail = 0;
    uint32_t *loop_depth = NULL;
    uint8_t *loop_header = NULL;
    bool ok = false;

    (void)mod;
    if (cfg->code_len != fn->code_len || cfg->code_len == 0u) {
        return cfg_fail(err, "CFG code length mismatch");
    }
    if (cfg->nblocks == 0u || cfg->nblocks > cfg->code_len ||
        cfg->blocks == NULL || cfg->pc_block == NULL) {
        return cfg_fail(err, "invalid CFG block table");
    }
    if (cfg->nrpo == 0u || cfg->nrpo > cfg->nblocks ||
        cfg->rpo_blocks == NULL) {
        return cfg_fail(err, "invalid CFG reverse postorder table");
    }
    if (cfg->nloops > 0u && cfg->loops == NULL) {
        return cfg_fail(err, "missing CFG loop table");
    }
    for (b = 0; b < cfg->nblocks; b++) {
        const IrCfgBlock *blk = &cfg->blocks[b];
        if (blk->id != b) {
            return cfg_fail(err, "CFG block id mismatch");
        }
        if (b == 0u) {
            if (blk->start_pc != 0u) {
                return cfg_fail(err, "CFG entry block does not start at 0");
            }
        } else if (blk->start_pc != prev_end + 1u) {
            return cfg_fail(err, "CFG blocks are not contiguous");
        }
        if (blk->start_pc > blk->end_pc || blk->end_pc >= cfg->code_len) {
            return cfg_fail(err, "CFG block pc range out of bounds");
        }
        for (pc = blk->start_pc; pc <= blk->end_pc; pc++) {
            if (cfg->pc_block[pc] != b) {
                return cfg_fail(err, "CFG pc block map mismatch");
            }
        }
        prev_end = blk->end_pc;
    }
    if (prev_end != cfg->code_len - 1u) {
        return cfg_fail(err, "CFG blocks do not cover function code");
    }
    if (cfg->blocks[0].reachable != 1u) {
        return cfg_fail(err, "CFG entry block is unreachable");
    }
    for (b = 0; b < cfg->nblocks; b++) {
        const IrCfgBlock *blk = &cfg->blocks[b];
        const BcInstr *last_ins = &fn->code[blk->end_pc];
        BcOp last_op = (BcOp)last_ins->op;
        uint32_t si;
        if (blk->reachable > 1u || blk->is_loop_header > 1u) {
            return cfg_fail(err, "invalid CFG block flags");
        }
        if (blk->npreds > 0u && blk->preds == NULL) {
            return cfg_fail(err, "missing CFG predecessor table");
        }
        if (!blk->reachable) {
            if (blk->idom != IR_CFG_NO_BLOCK ||
                blk->rpo != IR_CFG_NO_BLOCK || blk->loop_depth != 0u) {
                return cfg_fail(err, "invalid unreachable CFG block state");
            }
        } else {
            reachable_count++;
            if (blk->rpo >= cfg->nrpo ||
                cfg->rpo_blocks[blk->rpo] != b) {
                return cfg_fail(err, "CFG reverse postorder mismatch");
            }
            if (b == 0u) {
                if (blk->idom != 0u) {
                    return cfg_fail(err, "CFG entry idom must be self");
                }
            } else {
                if (blk->idom >= cfg->nblocks || blk->idom == b ||
                    !cfg->blocks[blk->idom].reachable) {
                    return cfg_fail(err, "invalid CFG immediate dominator");
                }
                if (dom_first[b] == IR_CFG_NO_BLOCK) {
                    return cfg_fail(err, "CFG dominator chain broken");
                }
                for (si = 0; si < blk->npreds; si++) {
                    uint32_t p = blk->preds[si].target;
                    if (!cfg->blocks[p].reachable) {
                        continue;
                    }
                    if (dom_first[p] < dom_first[blk->idom] ||
                        dom_last[p] > dom_last[blk->idom]) {
                        return cfg_fail(err,
                                        "CFG idom does not dominate predecessor");
                    }
                }
            }
        }
        if (blk->nsucc > 2u) {
            return cfg_fail(err, "CFG block has too many successors");
        }
        for (si = 0; si < blk->nsucc; si++) {
            const IrCfgEdge *e = &blk->succ[si];
            uint32_t sj;
            if (e->target >= cfg->nblocks ||
                e->kind > (uint8_t)IR_CFG_EDGE_BRANCH_FALSE ||
                e->at_pc != blk->end_pc) {
                return cfg_fail(err, "invalid CFG successor edge");
            }
            if (blk->reachable && !cfg->blocks[e->target].reachable) {
                return cfg_fail(err, "reachable block has unreachable successor");
            }
            for (sj = 0; sj < si; sj++) {
                if (blk->succ[sj].target == e->target) {
                    return cfg_fail(err, "duplicate CFG successor target");
                }
            }
        }
        if (last_op == BC_JMP) {
            if (last_ins->operand >= cfg->code_len ||
                blk->nsucc != 1u ||
                blk->succ[0].kind != (uint8_t)IR_CFG_EDGE_JUMP ||
                blk->succ[0].target != cfg->pc_block[last_ins->operand]) {
                return cfg_fail(err, "invalid CFG jump edge");
            }
        } else if (last_op == BC_JMP_IF_FALSE ||
                   last_op == BC_JMP_IF_TRUE) {
            uint8_t kind = last_op == BC_JMP_IF_TRUE
                               ? (uint8_t)IR_CFG_EDGE_BRANCH_TRUE
                               : (uint8_t)IR_CFG_EDGE_BRANCH_FALSE;
            uint32_t target;
            if (last_ins->operand >= cfg->code_len) {
                return cfg_fail(err, "CFG branch target out of range");
            }
            target = cfg->pc_block[last_ins->operand];
            if (!cfg_edge_present(blk, target, kind, blk->end_pc)) {
                return cfg_fail(err, "missing CFG branch edge");
            }
            if (blk->end_pc + 1u >= cfg->code_len) {
                return cfg_fail(err, "conditional branch at end of function");
            }
            {
                uint32_t ft = cfg->pc_block[blk->end_pc + 1u];
                if (ft == target) {
                    if (blk->nsucc != 1u) {
                        return cfg_fail(err,
                                        "branch/fallthrough edge not canonical");
                    }
                } else if (blk->nsucc != 2u ||
                           !cfg_edge_present(
                               blk, ft, (uint8_t)IR_CFG_EDGE_FALLTHROUGH,
                               blk->end_pc)) {
                    return cfg_fail(err, "missing CFG fallthrough edge");
                }
            }
        } else if (cfg_edge_is_terminal(last_op)) {
            if (blk->nsucc != 0u) {
                return cfg_fail(err, "CFG terminal block has successors");
            }
        } else {
            uint32_t ft;
            if (blk->end_pc + 1u >= cfg->code_len) {
                return cfg_fail(err, "CFG fallthrough past end");
            }
            ft = cfg->pc_block[blk->end_pc + 1u];
            if (blk->nsucc != 1u ||
                blk->succ[0].target != ft ||
                blk->succ[0].kind !=
                    (uint8_t)IR_CFG_EDGE_FALLTHROUGH) {
                return cfg_fail(err, "invalid CFG fallthrough edge");
            }
        }
        if (blk->npreds > 0u && blk->preds == NULL) {
            return cfg_fail(err, "missing CFG predecessor table");
        }
        for (si = 0; si < blk->npreds; si++) {
            const IrCfgEdge *pe = &blk->preds[si];
            if (pe->target >= cfg->nblocks ||
                pe->kind > (uint8_t)IR_CFG_EDGE_BRANCH_FALSE ||
                pe->at_pc != cfg->blocks[pe->target].end_pc) {
                return cfg_fail(err, "invalid CFG predecessor edge");
            }
            if (si > 0u && blk->preds[si - 1u].target >= pe->target) {
                return cfg_fail(err, "CFG predecessors not sorted/unique");
            }
            if (!cfg_edge_present(&cfg->blocks[pe->target], b, pe->kind,
                                  pe->at_pc)) {
                return cfg_fail(err, "CFG predecessor has no matching edge");
            }
        }
        for (si = 0; si < blk->nsucc; si++) {
            const IrCfgEdge *e = &blk->succ[si];
            if (!cfg_pred_present(&cfg->blocks[e->target], b, e->kind,
                                  e->at_pc)) {
                return cfg_fail(err, "CFG successor has no matching predecessor");
            }
        }
    }
    for (b = 0; b < cfg->nrpo; b++) {
        uint32_t blk = cfg->rpo_blocks[b];
        if (blk >= cfg->nblocks || !cfg->blocks[blk].reachable ||
            cfg->blocks[blk].rpo != b) {
            return cfg_fail(err, "invalid CFG reverse postorder permutation");
        }
    }
    for (b = 0; b < cfg->nblocks; b++) {
        if (cfg->dom_first[b] != dom_first[b] ||
            cfg->dom_last[b] != dom_last[b]) {
            return cfg_fail(err, "CFG dominator numbering mismatch");
        }
    }
    if (reachable_count != cfg->nrpo) {
        return cfg_fail(err, "CFG reachable count mismatch");
    }
    if (cfg->rpo_blocks[0] != 0u) {
        return cfg_fail(err, "CFG reverse postorder must start at entry");
    }
    /* Recompute reachability from entry and compare flags. */
    if (!cfg_calloc(cfg->nblocks, sizeof(uint8_t), (void **)&reach, err) ||
        !cfg_calloc(cfg->nblocks, sizeof(uint32_t), (void **)&queue, err)) {
        goto done;
    }
    reach[0] = 1;
    queue[qtail++] = 0;
    while (qhead < qtail) {
        uint32_t cur = queue[qhead++];
        uint32_t si;
        for (si = 0; si < cfg->blocks[cur].nsucc; si++) {
            uint32_t t = cfg->blocks[cur].succ[si].target;
            if (!reach[t]) {
                reach[t] = 1;
                if (qtail >= cfg->nblocks) {
                    (void)cfg_fail(err, "CFG reachability queue overflow");
                    goto done;
                }
                queue[qtail++] = t;
            }
        }
    }
    for (b = 0; b < cfg->nblocks; b++) {
        if ((cfg->blocks[b].reachable != 0u) != (reach[b] != 0u)) {
            (void)cfg_fail(err, "CFG reachability flags inconsistent");
            goto done;
        }
    }
    /* Validate natural loop table against dominators and block flags. */
    if (!cfg_calloc(cfg->nblocks, sizeof(uint32_t), (void **)&loop_depth,
                    err) ||
        !cfg_calloc(cfg->nblocks, sizeof(uint8_t), (void **)&loop_header,
                    err)) {
        goto done;
    }
    for (uint32_t li = 0; li < cfg->nloops; li++) {
        const IrCfgLoop *loop = &cfg->loops[li];
        uint32_t h = loop->header;
        uint32_t j;
        if (h >= cfg->nblocks || !cfg->blocks[h].reachable) {
            (void)cfg_fail(err, "invalid CFG loop header");
            goto done;
        }
        if (li > 0u && cfg->loops[li - 1u].header >= h) {
            (void)cfg_fail(err, "CFG loops not sorted/unique by header");
            goto done;
        }
        if (loop->nlatches == 0u || loop->latches == NULL ||
            loop->nbody == 0u || loop->body == NULL) {
            (void)cfg_fail(err, "invalid CFG loop table");
            goto done;
        }
        loop_header[h] = 1;
        for (j = 0; j < loop->nlatches; j++) {
            uint32_t latch = loop->latches[j];
            uint32_t si;
            bool edge = false;
            if (latch >= cfg->nblocks || !cfg->blocks[latch].reachable) {
                (void)cfg_fail(err, "invalid CFG loop latch");
                goto done;
            }
            if (j > 0u && loop->latches[j - 1u] >= latch) {
                (void)cfg_fail(err, "CFG loop latches not sorted/unique");
                goto done;
            }
            if (!cfg_dominates(cfg, h, latch)) {
                (void)cfg_fail(err, "CFG loop header does not dominate latch");
                goto done;
            }
            for (si = 0; si < cfg->blocks[latch].nsucc; si++) {
                if (cfg->blocks[latch].succ[si].target == h) {
                    edge = true;
                }
            }
            if (!edge) {
                (void)cfg_fail(err, "CFG loop latch has no edge to header");
                goto done;
            }
        }
        for (j = 0; j < loop->nbody; j++) {
            uint32_t blk = loop->body[j];
            uint32_t pi;
            if (blk >= cfg->nblocks || !cfg->blocks[blk].reachable) {
                (void)cfg_fail(err, "invalid CFG loop body block");
                goto done;
            }
            if (j > 0u && loop->body[j - 1u] >= blk) {
                (void)cfg_fail(err, "CFG loop body not sorted/unique");
                goto done;
            }
            if (!cfg_dominates(cfg, h, blk)) {
                (void)cfg_fail(err,
                               "CFG loop body outside header dominance");
                goto done;
            }
            if (loop_depth[blk] == UINT32_MAX) {
                (void)cfg_fail(err, "CFG loop depth overflow");
                goto done;
            }
            loop_depth[blk]++;
            for (pi = 0; pi < cfg->blocks[blk].npreds; pi++) {
                uint32_t p = cfg->blocks[blk].preds[pi].target;
                if (!cfg->blocks[p].reachable) {
                    continue;
                }
                if (cfg_dominates(cfg, h, p) &&
                    !cfg_u32_sorted_contains(loop->body, loop->nbody, p)) {
                    (void)cfg_fail(err, "CFG loop body not predecessor-closed");
                    goto done;
                }
            }
        }
        if (!cfg_u32_sorted_contains(loop->body, loop->nbody, h)) {
            (void)cfg_fail(err, "CFG loop body missing header");
            goto done;
        }
        for (j = 0; j < loop->nlatches; j++) {
            if (!cfg_u32_sorted_contains(loop->body, loop->nbody,
                                         loop->latches[j])) {
                (void)cfg_fail(err, "CFG loop body missing latch");
                goto done;
            }
        }
    }
    for (b = 0; b < cfg->nblocks; b++) {
        if (cfg->blocks[b].loop_depth != loop_depth[b] ||
            cfg->blocks[b].is_loop_header != loop_header[b]) {
            (void)cfg_fail(err, "CFG loop depth/header flags inconsistent");
            goto done;
        }
    }
    ok = true;
done:
    free(reach);
    free(queue);
    free(loop_depth);
    free(loop_header);
    return ok;
}

static bool cfg_validate_cfg(const BcModule *mod, const BcFunction *fn,
                             const IrCfg *cfg, const char **err) {
    uint32_t *dom_first = NULL;
    uint32_t *dom_last = NULL;
    bool ok;
    if (cfg->nblocks == 0u || cfg->blocks == NULL || cfg->dom_first == NULL ||
        cfg->dom_last == NULL) {
        return cfg_fail(err, "invalid CFG block table");
    }
    if (!cfg_number_dominators(cfg, &dom_first, &dom_last, err)) {
        return false;
    }
    ok = cfg_validate_table(mod, fn, cfg, dom_first, dom_last, err);
    free(dom_first);
    free(dom_last);
    return ok;
}

static bool ssa_version_available_at(const IrCfg *cfg, const IrSsa *ssa,
                                     uint32_t version, uint32_t block,
                                     uint32_t pc) {
    const IrSsaVersion *ver;
    if (version == 0u || version > ssa->nversions) {
        return false;
    }
    ver = &ssa->versions[version - 1u];
    if (ver->is_entry) {
        return true;
    }
    if (ver->is_phi) {
        return cfg_dominates(cfg, ver->block, block);
    }
    if (ver->block == block) {
        return ver->pc < pc;
    }
    return cfg_dominates(cfg, ver->block, block);
}

static bool ssa_version_available_at_end(const IrCfg *cfg, const IrSsa *ssa,
                                         uint32_t version, uint32_t block) {
    const IrSsaVersion *ver;
    if (version == 0u || version > ssa->nversions) {
        return false;
    }
    ver = &ssa->versions[version - 1u];
    if (ver->is_entry) {
        return true;
    }
    if (ver->is_phi) {
        return cfg_dominates(cfg, ver->block, block);
    }
    if (ver->block == block) {
        return true;
    }
    return cfg_dominates(cfg, ver->block, block);
}

static bool cfg_validate_ssa(const BcModule *mod, const BcFunction *fn,
                             const IrCfg *cfg, const IrSsa *ssa,
                             const char **err) {
    uint32_t nloc = fn->local_count;
    uint32_t ne;
    uint32_t b;
    uint32_t pc;
    uint32_t *entry_for_slot = NULL;
    uint32_t *counts = NULL;
    uint32_t *cur = NULL;
    int32_t *phi_idx = NULL;
    uint8_t *ref = NULL;
    size_t cells = 0;
    bool ok = false;

    if (!ssa->available) {
        if (ssa->nloc != 0u || ssa->neligible != 0u ||
            ssa->slots != NULL || ssa->slot_index != NULL ||
            ssa->nblocks != 0u || ssa->blocks != NULL ||
            ssa->nversions != 0u || ssa->versions != NULL ||
            ssa->instrs != NULL) {
            return cfg_fail(err, "unavailable SSA view has active fields");
        }
        return true;
    }
    if (ssa->nloc != nloc || ssa->nblocks != cfg->nblocks ||
        ssa->neligible > nloc) {
        return cfg_fail(err, "SSA shape mismatch");
    }
    ne = ssa->neligible;
    if (ne > 0u && ssa->slots == NULL) {
        return cfg_fail(err, "missing SSA slot list");
    }
    if (nloc > 0u && ssa->slot_index == NULL) {
        return cfg_fail(err, "missing SSA slot index");
    }
    if (ssa->nblocks > 0u && ssa->blocks == NULL) {
        return cfg_fail(err, "missing SSA block table");
    }
    if (cfg->code_len > 0u && ssa->instrs == NULL) {
        return cfg_fail(err, "missing SSA instruction map");
    }
    if (ne == 0u && ssa->nversions != 0u) {
        return cfg_fail(err, "SSA has versions without eligible locals");
    }
    if (ssa->nversions > 0u && ssa->versions == NULL) {
        return cfg_fail(err, "missing SSA version table");
    }
    if (ne > 0u && ssa->nversions < ne) {
        return cfg_fail(err, "SSA missing entry versions");
    }
    if (!cfg_calloc(ne == 0u ? 1u : ne, sizeof(uint32_t),
                    (void **)&entry_for_slot, err)) {
        return false;
    }
    if (!cfg_calloc(nloc == 0u ? 1u : nloc, sizeof(uint8_t),
                    (void **)&ref, err)) {
        goto done;
    }
    for (pc = 0; pc < fn->code_len; pc++) {
        const BcInstr *ins = &fn->code[pc];
        if ((BcOp)ins->op == BC_MAKE_REF && ins->operand < nloc) {
            ref[ins->operand] = 1;
        }
    }
    if (ne > 0u) {
        uint32_t prev = UINT32_MAX;
        for (uint32_t ei = 0; ei < ne; ei++) {
            uint32_t slot = ssa->slots[ei];
            if (slot >= nloc || (ei > 0u && slot <= prev)) {
                (void)cfg_fail(err, "SSA slot list invalid");
                goto done;
            }
            if (ssa->slot_index[slot] != ei) {
                (void)cfg_fail(err, "SSA slot index mismatch");
                goto done;
            }
            prev = slot;
        }
    }
    for (uint32_t slot = 0; slot < nloc; slot++) {
        uint32_t idx = ssa->slot_index[slot];
        bool expected = !ref[slot] && cfg_scalar_type(mod, fn->local_types[slot]);
        if (expected) {
            if (idx >= ne || ssa->slots[idx] != slot) {
                (void)cfg_fail(err, "SSA missing eligible local");
                goto done;
            }
        } else if (idx != UINT32_MAX) {
            (void)cfg_fail(err, "SSA ineligible local has slot index");
            goto done;
        }
    }
    if (!cfg_calloc(ssa->nversions == 0u ? 1u : ssa->nversions,
                    sizeof(uint32_t), (void **)&counts, err)) {
        goto done;
    }
    for (uint32_t vi = 0; vi < ssa->nversions; vi++) {
        const IrSsaVersion *ver = &ssa->versions[vi];
        uint32_t ei;
        if (ver->id != vi + 1u || ver->slot >= nloc ||
            ver->block >= cfg->nblocks ||
            !cfg->blocks[ver->block].reachable) {
            (void)cfg_fail(err, "invalid SSA version header");
            goto done;
        }
        ei = ssa->slot_index[ver->slot];
        if (ei >= ne) {
            (void)cfg_fail(err, "SSA version uses ineligible slot");
            goto done;
        }
        if (ver->is_entry > 1u || ver->is_phi > 1u ||
            (ver->is_entry && ver->is_phi)) {
            (void)cfg_fail(err, "invalid SSA version flags");
            goto done;
        }
        if (ver->is_entry) {
            if (ver->pc != UINT32_MAX || ver->block != 0u ||
                ver->const_valid || ver->copy_valid ||
                ver->const_op != 0u || ver->const_operand != 0u ||
                ver->const_imm != 0u || ver->copy_src_slot != 0u ||
                ver->copy_src_version != 0u ||
                ver->is_param != (ver->slot < fn->nparams ? 1u : 0u)) {
                (void)cfg_fail(err, "invalid SSA entry version");
                goto done;
            }
            if (entry_for_slot[ei] != 0u) {
                (void)cfg_fail(err, "duplicate SSA entry version");
                goto done;
            }
            entry_for_slot[ei] = ver->id;
        } else if (ver->is_phi) {
            if (ver->pc != cfg->blocks[ver->block].start_pc ||
                ver->const_valid || ver->copy_valid ||
                ver->const_op != 0u || ver->const_operand != 0u ||
                ver->const_imm != 0u || ver->copy_src_slot != 0u ||
                ver->copy_src_version != 0u || ver->is_param != 0u) {
                (void)cfg_fail(err, "invalid SSA phi version");
                goto done;
            }
        } else {
            const BcInstr *ins;
            if (ver->pc >= fn->code_len ||
                cfg->pc_block[ver->pc] != ver->block ||
                ver->is_param != 0u) {
                (void)cfg_fail(err, "invalid SSA definition location");
                goto done;
            }
            ins = &fn->code[ver->pc];
            if ((BcOp)ins->op != BC_STORE ||
                ins->operand != ver->slot ||
                ssa->instrs[ver->pc].def_version != ver->id) {
                (void)cfg_fail(err, "SSA definition does not match store");
                goto done;
            }
            if (ver->const_valid) {
                const BcInstr *prev;
                if (ver->copy_valid || ver->pc <= cfg->blocks[ver->block].start_pc) {
                    (void)cfg_fail(err, "invalid SSA constant definition");
                    goto done;
                }
                prev = &fn->code[ver->pc - 1u];
                if ((unsigned)ver->const_op >= (unsigned)BC_OP_COUNT ||
                    !cfg_push_matches_type(fn->local_types[ver->slot],
                                           (BcOp)ver->const_op) ||
                    (BcOp)prev->op != (BcOp)ver->const_op ||
                    prev->operand != ver->const_operand ||
                    prev->imm != ver->const_imm) {
                    (void)cfg_fail(err, "invalid SSA constant metadata");
                    goto done;
                }
            } else if (ver->const_op != 0u || ver->const_operand != 0u ||
                       ver->const_imm != 0u) {
                (void)cfg_fail(err, "stray SSA constant metadata");
                goto done;
            }
            if (ver->copy_valid) {
                const BcInstr *prev;
                if (ver->const_valid ||
                    ver->pc <= cfg->blocks[ver->block].start_pc) {
                    (void)cfg_fail(err, "invalid SSA copy definition");
                    goto done;
                }
                prev = &fn->code[ver->pc - 1u];
                if ((BcOp)prev->op != BC_LOAD ||
                    ver->copy_src_slot >= nloc ||
                    prev->operand != ver->copy_src_slot ||
                    ssa->slot_index[ver->copy_src_slot] >= ne ||
                    ver->copy_src_version == 0u ||
                    ver->copy_src_version > ssa->nversions ||
                    ssa->instrs[ver->pc - 1u].use_version !=
                        ver->copy_src_version ||
                    fn->local_types[ver->copy_src_slot] !=
                        fn->local_types[ver->slot]) {
                    (void)cfg_fail(err, "invalid SSA copy metadata");
                    goto done;
                }
            } else if (ver->copy_src_slot != 0u ||
                       ver->copy_src_version != 0u) {
                (void)cfg_fail(err, "stray SSA copy metadata");
                goto done;
            }
        }
    }
    if (ne > 0u) {
        for (uint32_t ei = 0; ei < ne; ei++) {
            if (entry_for_slot[ei] == 0u) {
                (void)cfg_fail(err, "missing SSA entry version for slot");
                goto done;
            }
        }
    }
    if (util_mul_overflow((size_t)cfg->nblocks, (size_t)ne, &cells) ||
        (cells > 0u &&
         !cfg_calloc(cells, sizeof(int32_t), (void **)&phi_idx, err))) {
        goto done;
    }
    for (size_t ci = 0; ci < cells; ci++) {
        phi_idx[ci] = -1;
    }
    if (ne > 0u && !cfg_calloc(ne, sizeof(uint32_t), (void **)&cur, err)) {
        goto done;
    }
    for (b = 0; b < cfg->nblocks; b++) {
        const IrSsaBlock *blk = &ssa->blocks[b];
        const IrCfgBlock *cblk = &cfg->blocks[b];
        uint32_t i;
        if (blk->block != b) {
            (void)cfg_fail(err, "SSA block id mismatch");
            goto done;
        }
        if (blk->nphis > 0u && blk->phis == NULL) {
            (void)cfg_fail(err, "missing SSA phi table");
            goto done;
        }
        if (!cblk->reachable && blk->nphis != 0u) {
            (void)cfg_fail(err, "SSA phi in unreachable block");
            goto done;
        }
        if (ne == 0u) {
            if (blk->entry_vers != NULL || blk->exit_vers != NULL) {
                (void)cfg_fail(err, "unexpected SSA block versions");
                goto done;
            }
        } else if (blk->entry_vers == NULL || blk->exit_vers == NULL) {
            (void)cfg_fail(err, "missing SSA block versions");
            goto done;
        }
        if (b == 0u && blk->nphis != 0u) {
            (void)cfg_fail(err, "SSA phi in entry block");
            goto done;
        }
        {
            uint32_t reach_preds = 0;
            for (uint32_t pi = 0; pi < cblk->npreds; pi++) {
                if (cfg->blocks[cblk->preds[pi].target].reachable) {
                    reach_preds++;
                }
            }
            for (i = 0; i < blk->nphis; i++) {
                const IrSsaPhi *phi = &blk->phis[i];
                const IrSsaVersion *pver;
                uint32_t ei;
                uint32_t j;
                if (i > 0u && blk->phis[i - 1u].slot >= phi->slot) {
                    (void)cfg_fail(err, "SSA phis not sorted/unique by slot");
                    goto done;
                }
                if (phi->slot >= nloc || phi->version == 0u ||
                    phi->version > ssa->nversions) {
                    (void)cfg_fail(err, "invalid SSA phi");
                    goto done;
                }
                ei = ssa->slot_index[phi->slot];
                if (ei >= ne) {
                    (void)cfg_fail(err, "SSA phi slot ineligible");
                    goto done;
                }
                pver = &ssa->versions[phi->version - 1u];
                if (!pver->is_phi || pver->block != b ||
                    pver->slot != phi->slot) {
                    (void)cfg_fail(err, "SSA phi version mismatch");
                    goto done;
                }
                if (phi_idx[(size_t)b * ne + ei] != -1) {
                    (void)cfg_fail(err, "duplicate SSA phi slot");
                    goto done;
                }
                phi_idx[(size_t)b * ne + ei] = (int32_t)i;
                if (phi->nincoming != reach_preds ||
                    (phi->nincoming > 0u && phi->incoming == NULL)) {
                    (void)cfg_fail(err, "invalid SSA phi incoming table");
                    goto done;
                }
                {
                    uint32_t pos = 0;
                    for (uint32_t pi = 0; pi < cblk->npreds; pi++) {
                        uint32_t p = cblk->preds[pi].target;
                        const IrSsaVersion *iver;
                        if (!cfg->blocks[p].reachable) {
                            continue;
                        }
                        if (pos >= phi->nincoming) {
                            (void)cfg_fail(err, "SSA phi incoming overflow");
                            goto done;
                        }
                        j = phi->incoming[pos++];
                        if (j == 0u || j > ssa->nversions) {
                            (void)cfg_fail(err,
                                           "SSA phi incoming version out of range");
                            goto done;
                        }
                        iver = &ssa->versions[j - 1u];
                        if (iver->slot != phi->slot ||
                            !ssa_version_available_at_end(cfg, ssa, j, p)) {
                            (void)cfg_fail(err,
                                           "invalid SSA phi incoming version");
                            goto done;
                        }
                    }
                }
            }
        }
        if (!cblk->reachable) {
            for (pc = cblk->start_pc; pc <= cblk->end_pc; pc++) {
                if (ssa->instrs[pc].def_version != 0u ||
                    ssa->instrs[pc].use_version != 0u) {
                    (void)cfg_fail(err,
                                   "SSA instruction in unreachable block");
                    goto done;
                }
            }
            for (uint32_t ei = 0; ei < ne; ei++) {
                if (blk->entry_vers[ei] != 0u ||
                    blk->exit_vers[ei] != 0u) {
                    (void)cfg_fail(err,
                                   "SSA unreachable block has versions");
                    goto done;
                }
            }
            continue;
        }
        for (uint32_t ei = 0; ei < ne; ei++) {
            uint32_t v = blk->entry_vers[ei];
            if (v == 0u || v > ssa->nversions ||
                ssa->versions[v - 1u].slot != ssa->slots[ei]) {
                (void)cfg_fail(err, "invalid SSA block entry version");
                goto done;
            }
            cur[ei] = v;
        }
        for (i = 0; i < blk->nphis; i++) {
            uint32_t ei = ssa->slot_index[blk->phis[i].slot];
            if (cur[ei] != blk->phis[i].version) {
                (void)cfg_fail(err, "SSA block entry does not match phi");
                goto done;
            }
        }
        for (pc = cblk->start_pc; pc <= cblk->end_pc; pc++) {
            const BcInstr *ins = &fn->code[pc];
            const IrSsaInstr *si = &ssa->instrs[pc];
            BcOp op = (BcOp)ins->op;
            if (op == BC_LOAD && ins->operand < nloc &&
                ssa->slot_index[ins->operand] < ne) {
                uint32_t ei = ssa->slot_index[ins->operand];
                uint32_t uv = si->use_version;
                if (si->def_version != 0u || uv == 0u ||
                    uv > ssa->nversions || uv != cur[ei] ||
                    !ssa_version_available_at(cfg, ssa, uv, b, pc)) {
                    (void)cfg_fail(err, "invalid SSA load use version");
                    goto done;
                }
                if (counts[uv - 1u] == UINT32_MAX) {
                    (void)cfg_fail(err, "SSA use count overflow");
                    goto done;
                }
                counts[uv - 1u]++;
            } else if (op == BC_STORE && ins->operand < nloc &&
                       ssa->slot_index[ins->operand] < ne) {
                uint32_t ei = ssa->slot_index[ins->operand];
                uint32_t dv = si->def_version;
                if (si->use_version != 0u || dv == 0u ||
                    dv > ssa->nversions ||
                    ssa->versions[dv - 1u].is_entry ||
                    ssa->versions[dv - 1u].is_phi ||
                    ssa->versions[dv - 1u].block != b ||
                    ssa->versions[dv - 1u].pc != pc ||
                    ssa->versions[dv - 1u].slot != ins->operand) {
                    (void)cfg_fail(err, "invalid SSA store definition");
                    goto done;
                }
                cur[ei] = dv;
            } else if (si->def_version != 0u || si->use_version != 0u) {
                (void)cfg_fail(err, "unexpected SSA instruction mapping");
                goto done;
            }
        }
        for (uint32_t ei = 0; ei < ne; ei++) {
            uint32_t ev = blk->exit_vers[ei];
            if (ev == 0u || ev != cur[ei] ||
                ev > ssa->nversions ||
                ssa->versions[ev - 1u].slot != ssa->slots[ei]) {
                (void)cfg_fail(err, "invalid SSA block exit version");
                goto done;
            }
        }
    }
    if (ne > 0u) {
        for (uint32_t ei = 0; ei < ne; ei++) {
            if (ssa->blocks[0].entry_vers[ei] != entry_for_slot[ei]) {
                (void)cfg_fail(err, "SSA entry block version mismatch");
                goto done;
            }
        }
    }
    /* Phi edge consistency and phi use counts. */
    for (b = 0; b < cfg->nblocks; b++) {
        const IrCfgBlock *cblk = &cfg->blocks[b];
        uint32_t si;
        if (!cblk->reachable) {
            continue;
        }
        for (si = 0; si < cblk->nsucc; si++) {
            uint32_t s = cblk->succ[si].target;
            const IrCfgBlock *sblk = &cfg->blocks[s];
            uint32_t pos = 0;
            uint32_t pi;
            if (!sblk->reachable) {
                continue;
            }
            for (pi = 0; pi < sblk->npreds; pi++) {
                uint32_t p = sblk->preds[pi].target;
                if (!cfg->blocks[p].reachable) {
                    continue;
                }
                if (p == b) {
                    break;
                }
                pos++;
            }
            for (uint32_t ei = 0; ei < ne; ei++) {
                int32_t idx = phi_idx[(size_t)s * ne + ei];
                if (idx >= 0) {
                    const IrSsaPhi *phi = &ssa->blocks[s].phis[idx];
                    uint32_t v;
                    if (pos >= phi->nincoming) {
                        (void)cfg_fail(err, "SSA phi edge overflow");
                        goto done;
                    }
                    v = phi->incoming[pos];
                    if (v != ssa->blocks[b].exit_vers[ei]) {
                        (void)cfg_fail(err, "SSA phi incoming mismatch");
                        goto done;
                    }
                    if (counts[v - 1u] == UINT32_MAX) {
                        (void)cfg_fail(err, "SSA use count overflow");
                        goto done;
                    }
                    counts[v - 1u]++;
                } else if (ssa->blocks[s].entry_vers[ei] !=
                           ssa->blocks[b].exit_vers[ei]) {
                    (void)cfg_fail(err,
                                   "SSA edge without phi has differing versions");
                    goto done;
                }
            }
        }
    }
    for (uint32_t vi = 0; vi < ssa->nversions; vi++) {
        if (ssa->versions[vi].use_count != counts[vi]) {
            (void)cfg_fail(err, "SSA version use count mismatch");
            goto done;
        }
    }
    ok = true;
done:
    free(entry_for_slot);
    free(counts);
    free(cur);
    free(phi_idx);
    free(ref);
    return ok;
}

static bool cfg_validate(const BcModule *mod, const BcFunction *fn,
                         const IrCfg *cfg, const IrSsa *ssa,
                         const char **err) {
    if (mod == NULL || fn == NULL || cfg == NULL || ssa == NULL) {
        return cfg_fail(err, "null argument to CFG/SSA verifier");
    }
    if (!cfg_validate_cfg(mod, fn, cfg, err)) {
        return false;
    }
    if (!cfg_validate_ssa(mod, fn, cfg, ssa, err)) {
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Strict structural comparison against a freshly built view           */
/* ------------------------------------------------------------------ */

static bool cfg_edge_equal(const IrCfgEdge *a, const IrCfgEdge *b) {
    return a->target == b->target && a->kind == b->kind &&
           a->at_pc == b->at_pc;
}

static bool cfg_equal(const IrCfg *a, const IrCfg *b) {
    uint32_t i;
    if (a->code_len != b->code_len || a->nblocks != b->nblocks ||
        a->nrpo != b->nrpo || a->nloops != b->nloops) {
        return false;
    }
    for (i = 0; i < a->code_len; i++) {
        if (a->pc_block[i] != b->pc_block[i]) {
            return false;
        }
    }
    for (i = 0; i < a->nrpo; i++) {
        if (a->rpo_blocks[i] != b->rpo_blocks[i]) {
            return false;
        }
    }
    for (i = 0; i < a->nblocks; i++) {
        const IrCfgBlock *x = &a->blocks[i];
        const IrCfgBlock *y = &b->blocks[i];
        uint32_t j;
        if (x->id != y->id || x->start_pc != y->start_pc ||
            x->end_pc != y->end_pc || x->reachable != y->reachable ||
            x->is_loop_header != y->is_loop_header ||
            x->loop_depth != y->loop_depth || x->idom != y->idom ||
            x->rpo != y->rpo || x->nsucc != y->nsucc ||
            x->npreds != y->npreds) {
            return false;
        }
        for (j = 0; j < x->nsucc; j++) {
            if (!cfg_edge_equal(&x->succ[j], &y->succ[j])) {
                return false;
            }
        }
        for (j = 0; j < x->npreds; j++) {
            if (!cfg_edge_equal(&x->preds[j], &y->preds[j])) {
                return false;
            }
        }
    }
    for (i = 0; i < a->nloops; i++) {
        const IrCfgLoop *x = &a->loops[i];
        const IrCfgLoop *y = &b->loops[i];
        uint32_t j;
        if (x->header != y->header || x->nlatches != y->nlatches ||
            x->nbody != y->nbody) {
            return false;
        }
        for (j = 0; j < x->nlatches; j++) {
            if (x->latches[j] != y->latches[j]) {
                return false;
            }
        }
        for (j = 0; j < x->nbody; j++) {
            if (x->body[j] != y->body[j]) {
                return false;
            }
        }
    }
    return true;
}

static bool ssa_version_equal(const IrSsaVersion *a, const IrSsaVersion *b) {
    return a->id == b->id && a->slot == b->slot && a->block == b->block &&
           a->pc == b->pc && a->is_entry == b->is_entry &&
           a->is_phi == b->is_phi && a->is_param == b->is_param &&
           a->const_valid == b->const_valid &&
           a->const_op == b->const_op &&
           a->const_operand == b->const_operand &&
           a->const_imm == b->const_imm &&
           a->copy_valid == b->copy_valid &&
           a->copy_src_slot == b->copy_src_slot &&
           a->copy_src_version == b->copy_src_version &&
           a->use_count == b->use_count;
}

static bool ssa_equal(const IrSsa *a, const IrSsa *b, uint32_t code_len) {
    uint32_t i;
    if (a->available != b->available || a->nloc != b->nloc ||
        a->neligible != b->neligible || a->nblocks != b->nblocks ||
        a->nversions != b->nversions) {
        return false;
    }
    if ((a->slots == NULL) != (b->slots == NULL) ||
        (a->slot_index == NULL) != (b->slot_index == NULL) ||
        (a->blocks == NULL) != (b->blocks == NULL) ||
        (a->versions == NULL) != (b->versions == NULL) ||
        (a->instrs == NULL) != (b->instrs == NULL)) {
        return false;
    }
    for (i = 0; i < a->neligible; i++) {
        if (a->slots[i] != b->slots[i]) {
            return false;
        }
    }
    for (i = 0; i < a->nloc; i++) {
        if (a->slot_index[i] != b->slot_index[i]) {
            return false;
        }
    }
    for (i = 0; i < a->nversions; i++) {
        if (!ssa_version_equal(&a->versions[i], &b->versions[i])) {
            return false;
        }
    }
    for (i = 0; i < a->nblocks; i++) {
        const IrSsaBlock *x = &a->blocks[i];
        const IrSsaBlock *y = &b->blocks[i];
        uint32_t j;
        if (x->block != y->block || x->nphis != y->nphis) {
            return false;
        }
        if ((x->phis == NULL) != (y->phis == NULL)) {
            return false;
        }
        for (j = 0; j < x->nphis; j++) {
            const IrSsaPhi *px = &x->phis[j];
            const IrSsaPhi *py = &y->phis[j];
            uint32_t k;
            if (px->slot != py->slot || px->version != py->version ||
                px->nincoming != py->nincoming ||
                (px->incoming == NULL) != (py->incoming == NULL)) {
                return false;
            }
            for (k = 0; k < px->nincoming; k++) {
                if (px->incoming[k] != py->incoming[k]) {
                    return false;
                }
            }
        }
        if ((x->entry_vers == NULL) != (y->entry_vers == NULL) ||
            (x->exit_vers == NULL) != (y->exit_vers == NULL)) {
            return false;
        }
        for (j = 0; j < a->neligible; j++) {
            if (x->entry_vers != NULL &&
                (x->entry_vers[j] != y->entry_vers[j] ||
                 x->exit_vers[j] != y->exit_vers[j])) {
                return false;
            }
        }
    }
    if (a->instrs != NULL) {
        for (i = 0; i < code_len; i++) {
            if (a->instrs[i].def_version != b->instrs[i].def_version ||
                a->instrs[i].use_version != b->instrs[i].use_version) {
                return false;
            }
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Public build/verify entry points                                    */
/* ------------------------------------------------------------------ */

static bool ir_cfg_verify_impl(const BcModule *mod, const BcFunction *fn,
                               const IrCfg *cfg, const IrSsa *ssa,
                               const char **err) {
    IrCfg exp_cfg;
    IrSsa exp_ssa;
    bool eq;
    memset(&exp_cfg, 0, sizeof(exp_cfg));
    memset(&exp_ssa, 0, sizeof(exp_ssa));
    if (!cfg_construct(mod, fn, &exp_cfg, err)) {
        ir_cfg_destroy(&exp_cfg);
        return false;
    }
    if (!ssa_construct(mod, fn, &exp_cfg, &exp_ssa, err)) {
        ir_cfg_destroy(&exp_cfg);
        ir_ssa_destroy(&exp_ssa);
        return false;
    }
    eq = cfg_equal(cfg, &exp_cfg) && ssa_equal(ssa, &exp_ssa, cfg->code_len);
    ir_cfg_destroy(&exp_cfg);
    ir_ssa_destroy(&exp_ssa);
    if (!eq) {
        return cfg_fail(err, "CFG/SSA does not match verified bytecode");
    }
    return true;
}

bool ir_cfg_build(const BcModule *mod, const BcFunction *fn, IrCfg *out_cfg,
                  IrSsa *out_ssa, const char **err) {
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *err = NULL;
    if (out_cfg == NULL || out_ssa == NULL) {
        return cfg_fail(err, "null CFG/SSA output");
    }
    memset(out_cfg, 0, sizeof(*out_cfg));
    memset(out_ssa, 0, sizeof(*out_ssa));
    if (!cfg_construct(mod, fn, out_cfg, err)) {
        return false;
    }
    if (!ssa_construct(mod, fn, out_cfg, out_ssa, err)) {
        ir_cfg_destroy(out_cfg);
        return false;
    }
    if (!cfg_validate(mod, fn, out_cfg, out_ssa, err)) {
        ir_cfg_destroy(out_cfg);
        ir_ssa_destroy(out_ssa);
        return false;
    }
    return true;
}

bool ir_cfg_verify(const BcModule *mod, const BcFunction *fn,
                   const IrCfg *cfg, const IrSsa *ssa, const char **err) {
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *err = NULL;
    if (mod == NULL || fn == NULL || cfg == NULL || ssa == NULL) {
        return cfg_fail(err, "null argument to CFG/SSA verifier");
    }
    if (!cfg_validate(mod, fn, cfg, ssa, err)) {
        return false;
    }
    if (!ir_cfg_verify_impl(mod, fn, cfg, ssa, err)) {
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Deterministic textual CFG/SSA dump                                  */
/* ------------------------------------------------------------------ */

static const char *cfg_edge_kind_name(uint8_t kind) {
    switch ((IrCfgEdgeKind)kind) {
    case IR_CFG_EDGE_FALLTHROUGH: return "fallthrough";
    case IR_CFG_EDGE_JUMP: return "jump";
    case IR_CFG_EDGE_BRANCH_TRUE: return "branch_true";
    case IR_CFG_EDGE_BRANCH_FALSE: return "branch_false";
    default: return "invalid";
    }
}

static void cfg_fmt_u32_list(CfgBuf *b, const uint32_t *arr, uint32_t n) {
    uint32_t i;
    cbuf_str(b, "(");
    for (i = 0; i < n; i++) {
        if (i > 0u) {
            cbuf_str(b, ",");
        }
        cbuf_fmt(b, "%u", arr[i]);
    }
    cbuf_str(b, ")");
}

static void cfg_format_function(const BcModule *mod, uint32_t fi,
                                const BcFunction *fn, const IrCfg *cfg,
                                const IrSsa *ssa, CfgBuf *b) {
    uint32_t b_id;
    (void)mod;
    if ((fn->flags & BC_FUNC_EXTERN) != 0) {
        cbuf_fmt(b,
                 "func %u name=%.*s flags=%u nparams=%u locals=%u ret=%u extern\n",
                 fi, (int)fn->name_len,
                 fn->name != NULL ? (const char *)fn->name : "",
                 (unsigned)fn->flags, (unsigned)fn->nparams,
                 (unsigned)fn->local_count, (unsigned)fn->ret_type);
        return;
    }
    cbuf_fmt(b,
             "func %u name=%.*s flags=%u nparams=%u locals=%u ret=%u blocks=%u loops=%u ssa=%u versions=%u\n",
             fi, (int)fn->name_len,
             fn->name != NULL ? (const char *)fn->name : "",
             (unsigned)fn->flags, (unsigned)fn->nparams,
             (unsigned)fn->local_count, (unsigned)fn->ret_type,
             (unsigned)cfg->nblocks, (unsigned)cfg->nloops,
             (unsigned)ssa->available, (unsigned)ssa->nversions);
    if (ssa->available && ssa->neligible > 0u && ssa->blocks != NULL) {
        for (uint32_t ei = 0; ei < ssa->neligible; ei++) {
            uint32_t v = ssa->blocks[0].entry_vers[ei];
            cbuf_fmt(b, "  ssa_entry slot=%u v=%u param=%u\n",
                     (unsigned)ssa->slots[ei], (unsigned)v,
                     (unsigned)(ssa->versions[v - 1u].is_param));
        }
    }
    for (b_id = 0; b_id < cfg->nblocks; b_id++) {
        const IrCfgBlock *blk = &cfg->blocks[b_id];
        uint32_t i;
        cbuf_fmt(b, "  block %u pc=%u..%u reachable=%u idom=",
                 b_id, (unsigned)blk->start_pc, (unsigned)blk->end_pc,
                 (unsigned)blk->reachable);
        if (blk->idom == IR_CFG_NO_BLOCK) {
            cbuf_str(b, "-");
        } else {
            cbuf_fmt(b, "%u", (unsigned)blk->idom);
        }
        cbuf_str(b, " rpo=");
        if (blk->rpo == IR_CFG_NO_BLOCK) {
            cbuf_str(b, "-");
        } else {
            cbuf_fmt(b, "%u", (unsigned)blk->rpo);
        }
        cbuf_fmt(b, " depth=%u header=%u\n", (unsigned)blk->loop_depth,
                 (unsigned)blk->is_loop_header);
        for (i = 0; i < blk->nsucc; i++) {
            cbuf_fmt(b, "    succ kind=%s target=%u at=%u\n",
                     cfg_edge_kind_name(blk->succ[i].kind),
                     (unsigned)blk->succ[i].target,
                     (unsigned)blk->succ[i].at_pc);
        }
        for (i = 0; i < blk->npreds; i++) {
            cbuf_fmt(b, "    pred kind=%s from=%u at=%u\n",
                     cfg_edge_kind_name(blk->preds[i].kind),
                     (unsigned)blk->preds[i].target,
                     (unsigned)blk->preds[i].at_pc);
        }
        if (ssa->available && ssa->blocks != NULL) {
            const IrSsaBlock *sb = &ssa->blocks[b_id];
            for (i = 0; i < sb->nphis; i++) {
                const IrSsaPhi *phi = &sb->phis[i];
                uint32_t pos = 0;
                uint32_t pi;
                cbuf_fmt(b, "    phi slot=%u v=%u in=(",
                         (unsigned)phi->slot, (unsigned)phi->version);
                for (pi = 0; pi < blk->npreds; pi++) {
                    uint32_t p = blk->preds[pi].target;
                    if (!cfg->blocks[p].reachable) {
                        continue;
                    }
                    if (pos > 0u) {
                        cbuf_str(b, ",");
                    }
                    cbuf_fmt(b, "%u:%u", (unsigned)p,
                             (unsigned)phi->incoming[pos]);
                    pos++;
                }
                cbuf_str(b, ")\n");
            }
        }
        if (ssa->available && ssa->instrs != NULL) {
            uint32_t pc;
            for (pc = blk->start_pc; pc <= blk->end_pc; pc++) {
                const IrSsaInstr *si = &ssa->instrs[pc];
                if (si->use_version != 0u) {
                    cbuf_fmt(b, "    use pc=%u slot=%u v=%u\n",
                             (unsigned)pc,
                             (unsigned)fn->code[pc].operand,
                             (unsigned)si->use_version);
                }
                if (si->def_version != 0u) {
                    const IrSsaVersion *ver =
                        &ssa->versions[si->def_version - 1u];
                    cbuf_fmt(b, "    def pc=%u slot=%u v=%u",
                             (unsigned)pc, (unsigned)ver->slot,
                             (unsigned)si->def_version);
                    if (ver->const_valid) {
                        cbuf_fmt(b, " const=%s operand=%u imm=%llu",
                                 bc_op_name((BcOp)ver->const_op),
                                 (unsigned)ver->const_operand,
                                 (unsigned long long)ver->const_imm);
                    } else if (ver->copy_valid) {
                        cbuf_fmt(b, " copy=slot%u:v%u",
                                 (unsigned)ver->copy_src_slot,
                                 (unsigned)ver->copy_src_version);
                    }
                    cbuf_str(b, "\n");
                }
            }
        }
    }
    for (uint32_t li = 0; li < cfg->nloops; li++) {
        const IrCfgLoop *loop = &cfg->loops[li];
        cbuf_fmt(b, "  loop header=%u latches=", (unsigned)loop->header);
        cfg_fmt_u32_list(b, loop->latches, loop->nlatches);
        cbuf_str(b, " body=");
        cfg_fmt_u32_list(b, loop->body, loop->nbody);
        cbuf_str(b, "\n");
    }
}

bool ir_cfg_format_module(const BcModule *mod, char **out_data,
                          size_t *out_len, const char **err) {
    CfgBuf b;
    uint32_t fi;
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *err = NULL;
    if (out_data == NULL || out_len == NULL) {
        return cfg_fail(err, "null CFG/SSA dump output");
    }
    *out_data = NULL;
    *out_len = 0;
    if (mod == NULL) {
        return cfg_fail(err, "null module in CFG/SSA dump");
    }
    cbuf_init(&b);
    cbuf_fmt(&b, "cfg version %u ir_version %u main=%u nfuncs=%u\n",
             (unsigned)IR_CFG_VERSION, (unsigned)BC_VERSION,
             (unsigned)mod->main_index, (unsigned)mod->nfuncs);
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        IrCfg cfg;
        IrSsa ssa;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            cfg_format_function(mod, fi, fn, NULL, NULL, &b);
            continue;
        }
        if (!ir_cfg_build(mod, fn, &cfg, &ssa, err)) {
            cbuf_free(&b);
            return false;
        }
        if (!ir_cfg_verify(mod, fn, &cfg, &ssa, err)) {
            ir_cfg_destroy(&cfg);
            ir_ssa_destroy(&ssa);
            cbuf_free(&b);
            return false;
        }
        cfg_format_function(mod, fi, fn, &cfg, &ssa, &b);
        ir_cfg_destroy(&cfg);
        ir_ssa_destroy(&ssa);
    }
    if (!cbuf_ok(&b)) {
        cbuf_free(&b);
        return cfg_fail(err, "out of memory formatting CFG/SSA");
    }
    *out_data = b.data;
    *out_len = b.len;
    return true;
}
