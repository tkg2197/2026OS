#include <stddef.h>
#include "mod.h"
#include "initcode.h"

extern char trampoline[];
extern void swtch(context_t *old, context_t *new);

static proc_t proc_list[N_SCHED_SLOTS];
static proc_t *proczero;
static spinlock_t pid_lock;
static spinlock_t wait_lock;
static uint32 next_pid;

static struct run_queue {
    spinlock_t lk;
    proc_t *head;
    proc_t *tail;
} __attribute__((aligned(64))) run_queues[NCPU];

// All runnable transitions enqueue exactly once, with p->lk held.
static void make_runnable(proc_t *p)
{
    assert(spinlock_holding(&p->lk) &&
           (p->state == EMBRYO || p->state == RUNNING || p->state == SLEEPING),
           "make_runnable state");
    struct run_queue *q = &run_queues[p->last_hart];
    spinlock_acquire(&q->lk);
    p->state = RUNNABLE;
    p->run_next = NULL;
    if (q->tail)
        q->tail->run_next = p;
    else
        q->head = p;
    q->tail = p;
    spinlock_release(&q->lk);
}

static proc_t *next_runnable(int hart)
{
    int victim = hart;
    do {
        struct run_queue *q = &run_queues[victim];
        spinlock_acquire(&q->lk);
        proc_t *p = q->head;
        if (p) {
            q->head = p->run_next;
            if (!q->head)
                q->tail = NULL;
            p->run_next = NULL;
        }
        spinlock_release(&q->lk);
        // The dequeue reserves p. Never wait for p->lk under a queue lock.
        if (p)
            return p;
        if (++victim == HART_LIMIT)
            victim = FIRST_HART;
    } while (victim != hart);
    return NULL;
}

pgtbl_t proc_pgtbl_init(uint64 trapframe)
{
    pgtbl_t root = pmem_alloc(true);
    if (!root)
        return NULL;
    if (vm_mappages(root, TRAMPOLINE, (uint64)trampoline, PGSIZE, PTE_R | PTE_X) ||
        vm_mappages(root, TRAPFRAME, trapframe, PGSIZE, PTE_R | PTE_W))
    {
        vm_freewalk(root);
        return NULL;
    }
    return root;
}

static int load_initcode(proc_t *p)
{
    void *code = pmem_alloc(false);
    if (!code)
        return -1;
    assert(target_user_initcode_len <= PGSIZE, "initcode size");
    memmove(code, target_user_initcode, target_user_initcode_len);
    if (vm_mappages(p->pgtbl, USER_BASE, (uint64)code, PGSIZE, PTE_U | PTE_R | PTE_X))
    {
        pmem_free((uint64)code, false);
        return -1;
    }
    if (uvm_ustack_grow(p->pgtbl, 0, USER_STACK_TOP - PGSIZE) < 0)
        return -1;

    p->heap_base = p->heap_top = USER_HEAP_BASE;
    p->ustack_npage = 1;
    p->mmap = NULL;
    p->tf->sp = USER_STACK_TOP;
    p->tf->user_to_kern_epc = USER_BASE;
    // The instruction page was written as data before being executable.
    asm volatile("fence.i" ::: "memory");
    return 0;
}

static void uart_worker_entry(void)
{
    spinlock_release(&myproc()->lk);
    intr_on();
    uart_echo_worker();
}

void proc_wake_uart(void)
{
    proc_t *p = &proc_list[UART_WORKER_SLOT];
    spinlock_acquire(&p->lk);
    if (p->state == SLEEPING)
        make_runnable(p);
    spinlock_release(&p->lk);
}

void proc_init(void)
{
    spinlock_init(&pid_lock, "pid");
    spinlock_init(&wait_lock, "wait");
    next_pid = 1;
    for (int i = FIRST_HART; i < HART_LIMIT; i++)
        spinlock_init(&run_queues[i].lk, "run queue");
    for (int i = 0; i < N_SCHED_SLOTS; i++)
    {
        proc_t *p = &proc_list[i];
        spinlock_init(&p->lk, "proc");
        p->state = UNUSED;
        p->kstack = KSTACK(i);
        p->cwd = NULL;
        memset(p->open_file, 0, sizeof(p->open_file));
    }
    proc_t *worker = &proc_list[UART_WORKER_SLOT];
    worker->ctx.ra = (uint64)uart_worker_entry;
    worker->ctx.sp = worker->kstack + PGSIZE;
    spinlock_acquire(&worker->lk);
    worker->state = EMBRYO;
    worker->last_hart = mycpuid();
    make_runnable(worker);
    spinlock_release(&worker->lk);
}

static int alloc_pid(void)
{
    spinlock_acquire(&pid_lock);
    int pid = -1;
    if (next_pid <= 0x7fffffffu)
        pid = next_pid++;
    spinlock_release(&pid_lock);
    return pid;
}

proc_t *proc_alloc(void)
{
    proc_t *p;
    for (p = proc_list; p < proc_list + N_PROC; p++) {
        spinlock_acquire(&p->lk);
        if (p->state == UNUSED)
            goto found;
        spinlock_release(&p->lk);
    }
    return NULL;

found:
    p->state = EMBRYO;
    p->last_hart = mycpuid();
    spinlock_release(&p->lk);
    // Only the creator can access resources in an unpublished slot.
    p->slot_asid = (uint16)(p - proc_list + 1);
    p->tlb_clean_harts = 0; // A recycled slot can still be cached on any hart.
    p->pid = alloc_pid();
    if (p->pid < 0)
        goto fail;
    p->tf = pmem_alloc(true);
    if (!p->tf)
        goto fail;
    p->pgtbl = proc_pgtbl_init((uint64)p->tf);
    if (!p->pgtbl)
        goto fail;

    p->ctx = (context_t){ .ra = (uint64)proc_return, .sp = p->kstack + PGSIZE };
    spinlock_acquire(&p->lk);
    return p;

fail:
    spinlock_acquire(&p->lk);
    proc_free(p);
    spinlock_release(&p->lk);
    return NULL;
}

static void release_files(proc_t *p)
{
    for (int fd = 0; fd < N_OPEN_FILE_PER_PROC; fd++) {
        if (p->open_file[fd]) {
            file_close(p->open_file[fd]);
            p->open_file[fd] = NULL;
        }
    }
    if (p->cwd) {
        inode_put(p->cwd);
        p->cwd = NULL;
    }
}

void proc_free(proc_t *p)
{
    assert(spinlock_holding(&p->lk) &&
           (p->state == EMBRYO || p->state == ZOMBIE), "proc_free state");
    assert(p->state != ZOMBIE || spinlock_holding(&wait_lock), "proc_free wait lock");

    bool reaping_child = p->state == ZOMBIE;
    if (reaping_child)
        p->parent = NULL;
    p->state = REAPING;
    spinlock_release(&p->lk);
    if (reaping_child)
        spinlock_release(&wait_lock);

    release_files(p);
    uvm_destroy_pgtbl(p->pgtbl);
    if (p->tf)
        pmem_free((uint64)p->tf, true);
    while (p->mmap)
    {
        mmap_region_t *node = p->mmap;
        p->mmap = node->next;
        mmap_region_free(node);
    }

    p->pgtbl = NULL;
    p->tf = NULL;
    p->pid = 0;
    p->heap_base = p->heap_top = 0;
    p->ustack_npage = 0;
    p->exit_code = 0;
    p->sleep_space = NULL;
    p->name[0] = '\0';
    p->ctx = (context_t){0};
    // Restore the caller's lock contract before making the slot reusable.
    if (reaping_child)
        spinlock_acquire(&wait_lock);
    spinlock_acquire(&p->lk);
    p->state = UNUSED;
}

void proc_make_first(void)
{
    proc_t *p = proc_alloc();
    if (!p)
        panic("cannot allocate proczero");
    spinlock_release(&p->lk);
    if (load_initcode(p) < 0)
    {
        spinlock_acquire(&p->lk);
        proc_free(p);
        spinlock_release(&p->lk);
        panic("cannot load proczero");
    }
    memmove(p->name, "proczero", sizeof("proczero"));
    proczero = p;
    spinlock_acquire(&p->lk);
    make_runnable(p);
    spinlock_release(&p->lk);
}

void proc_return(void)
{
    proc_t *p = myproc();
    // First dispatch runs with the shared kernel page table active.
    p->tf->user_to_kern_satp = r_satp();
    p->tf->user_to_kern_sp = p->kstack + PGSIZE;
    p->tf->user_to_kern_trapvector = (uint64)trap_user_handler;
    spinlock_release(&p->lk);
    if (p == proczero) {
        fs_init();
        p->cwd = inode_get(ROOT_INODE);
        p->open_file[0] = file_open("/dev/stdin", FILE_OPEN_READ);
        p->open_file[1] = file_open("/dev/stdout", FILE_OPEN_WRITE);
        p->open_file[2] = file_open("/dev/stderr", FILE_OPEN_WRITE);
        assert(p->cwd && p->open_file[0] && p->open_file[1] && p->open_file[2],
               "proczero files");
    }
    trap_user_return();
}

static int copy_mmap(proc_t *child, const mmap_region_t *node)
{
    mmap_region_t **tail = &child->mmap;
    for (; node; node = node->next)
    {
        mmap_region_t *copy = mmap_region_alloc();
        if (!copy)
            return -1;
        *copy = *node;
        copy->next = NULL;
        *tail = copy;
        tail = &copy->next;
    }
    return 0;
}

int proc_fork(void)
{
    proc_t *parent = myproc();
    proc_t *child = proc_alloc();
    if (!child)
        return -1;
    spinlock_release(&child->lk);

    if (copy_mmap(child, parent->mmap) < 0 ||
        uvm_copy_pgtbl(parent->pgtbl, child->pgtbl, parent->heap_top,
                      parent->ustack_npage, parent->mmap) < 0)
    {
        spinlock_acquire(&child->lk);
        proc_free(child);
        spinlock_release(&child->lk);
        return -1;
    }
    child->cwd = inode_dup(parent->cwd);
    for (int fd = 0; fd < N_OPEN_FILE_PER_PROC; fd++)
        if (parent->open_file[fd])
            child->open_file[fd] = file_dup(parent->open_file[fd]);
    child->heap_base = parent->heap_base;
    child->heap_top = parent->heap_top;
    child->ustack_npage = parent->ustack_npage;
    // Only the user PC and the general registers (ra through t6) are inherited.
    child->tf->user_to_kern_epc = parent->tf->user_to_kern_epc;
    memmove(&child->tf->ra, &parent->tf->ra,
            sizeof(trapframe_t) - offsetof(trapframe_t, ra));
    child->tf->a0 = 0;
    memmove(child->name, parent->name, sizeof(child->name));
    int pid = child->pid;

    // While EMBRYO, the child can neither run nor be reaped.
    spinlock_acquire(&wait_lock);
    spinlock_acquire(&child->lk);
    child->parent = parent;
    make_runnable(child);
    spinlock_release(&child->lk);
    spinlock_release(&wait_lock);
#ifdef LAB6_TRACE
    printf("fork: %d -> %d\n", parent->pid, pid);
#endif
    return pid;
}

void proc_wake_one(proc_t *p, void *channel)
{
    spinlock_acquire(&p->lk);
    if (p->state == SLEEPING && p->sleep_space == channel)
        make_runnable(p);
    spinlock_release(&p->lk);
}

static void wake_waiter(proc_t *p)
{
    if (p)
        proc_wake_one(p, p);
}

static void proc_reparent(proc_t *parent)
{
    if (parent == proczero)
        return;
    bool adopted = false;
    for (proc_t *p = proc_list; p < proc_list + N_PROC; p++)
    {
        if (p->parent == parent)
        {
            p->parent = proczero;
            adopted = true;
        }
    }
    if (adopted)
        wake_waiter(proczero);
}

void proc_exit(int exit_code)
{
    proc_t *p = myproc();
    release_files(p);
    spinlock_acquire(&wait_lock);
    proc_reparent(p);
    wake_waiter(p->parent);

    spinlock_acquire(&p->lk);
    p->exit_code = exit_code;
    p->state = ZOMBIE;
    spinlock_release(&wait_lock);
    proc_sched();
    panic("zombie was scheduled");
}

int proc_wait(uint64 user_addr)
{
    proc_t *parent = myproc();
    spinlock_acquire(&wait_lock);
    for (;;)
    {
        bool has_child = false;
        for (proc_t *child = proc_list; child < proc_list + N_PROC; child++)
        {
            if (child->parent != parent)
                continue;
            has_child = true;
            spinlock_acquire(&child->lk);
            if (child->state == ZOMBIE)
            {
                int pid = child->pid;
                if (user_addr && uvm_copyout(parent->pgtbl, user_addr,
                                              (uint64)&child->exit_code, sizeof(int)) < 0)
                    pid = -1;
                else
                    proc_free(child);
                spinlock_release(&child->lk);
                spinlock_release(&wait_lock);
                return pid;
            }
            spinlock_release(&child->lk);
        }
        if (!has_child)
        {
            spinlock_release(&wait_lock);
            return -1;
        }
        proc_sleep(parent, &wait_lock);
    }
}

void proc_sleep_locked(proc_t *p, void *channel)
{
    p->sleep_space = channel;
    p->state = SLEEPING;
    proc_sched();
    p->sleep_space = NULL;
}

void proc_sleep(void *sleep_space, spinlock_t *lock)
{
    proc_t *p = myproc();
    assert(p && sleep_space && lock != &p->lk && spinlock_holding(lock),
           "proc_sleep: condition lock");

    // Holding both locks briefly closes the check-to-sleep window.
    spinlock_acquire(&p->lk);
    spinlock_release(lock);
    proc_sleep_locked(p, sleep_space);
    spinlock_release(&p->lk);
    spinlock_acquire(lock);
}

void proc_wakeup(void *sleep_space)
{
    proc_t *caller = myproc();
    for (proc_t *p = proc_list; p < proc_list + N_PROC; p++)
    {
        if (p == caller)
            continue;
        proc_wake_one(p, sleep_space);
    }
}

void proc_yield(void)
{
    proc_t *p = myproc();
    spinlock_acquire(&p->lk);
    assert(p->state == RUNNING, "proc_yield state");
    make_runnable(p);
    proc_sched();
    spinlock_release(&p->lk);
}

void proc_sched(void)
{
    proc_t *p = myproc();
    cpu_t *cpu = mycpu();
    assert(spinlock_holding(&p->lk) && cpu->noff == 1 &&
           p->state != RUNNING && !intr_get(), "proc_sched state");
    int intena = cpu->intena;
    swtch(&p->ctx, &cpu->ctx);
    // A different hart may have resumed this saved context.
    mycpu()->intena = intena;
}

void proc_scheduler(void)
{
    cpu_t *cpu = mycpu();
    const uint64 hartid = r_tp();
    cpu->proc = NULL;
    for (;;)
    {
        // Service pending interrupts, then keep them masked from dequeue to wfi.
        intr_on();
        intr_off();
        proc_t *p = next_runnable(hartid);
        if (!p) {
            asm volatile("wfi");
            continue;
        }
        spinlock_acquire(&p->lk);
        assert(p->state == RUNNABLE, "run queue state");
        p->last_hart = hartid;
        p->state = RUNNING;
        cpu->proc = p;
        if (p->tf && p->tf->user_to_kern_hartid != hartid)
            p->tf->user_to_kern_hartid = hartid;
        asm volatile("fence.i" ::: "memory");
        swtch(&cpu->ctx, &p->ctx);
        cpu->proc = NULL;
        spinlock_release(&p->lk);
    }
}
