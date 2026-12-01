#pragma once
#include "mod.h"

// Adjacent edits in one table share a journal record. Most operations fit
// entirely on the stack; longer transactions link extra kernel pages.
typedef struct {
    pte_t *first;
    unsigned count;
} vm_run_t;

typedef struct vm_log {
    struct vm_log *prev;
    vm_run_t *runs;
    unsigned used, capacity;
} vm_log_t;

typedef struct {
    pgtbl_t root;
    bool own_data;
    vm_log_t *head;
    vm_log_t first;
    vm_run_t local[8];
} vm_txn_t;

void vm_begin(vm_txn_t *tx, pgtbl_t root, bool own_data);
void vm_finish(vm_txn_t *tx, bool commit);
pte_t *vm_stage_table(vm_txn_t *tx, uint64 va);
int vm_stage_leaf(vm_txn_t *tx, pte_t *entry, uint64 pa, int perm);
// Stop at a missing subtree, a large leaf, or the requested 4 KiB PTE.
pte_t *vm_lookup(pgtbl_t root, uint64 va, int *level);
void vm_unmap_sparse(pgtbl_t root, uint64 va, uint64 len);
void vm_sync_table(pgtbl_t root);
