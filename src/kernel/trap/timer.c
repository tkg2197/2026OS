#include "mod.h"

// Each deadline is accessed only by its own hart with timer interrupts masked.
static uint64 next_deadline[NCPU];
static uint64 ticks;
static spinlock_t sleep_lock;
static proc_t *sleepers; // Earliest deadline first; FIFO for equal deadlines.

static void set_deadline(uint64 deadline)
{
    if (sbi_set_timer(deadline).error != SBI_SUCCESS)
        panic("sbi_set_timer");
}

void timer_init(void)
{
    uint64 deadline = r_time() + INTERVAL;
    next_deadline[mycpuid()] = deadline;
    set_deadline(deadline);
    w_sie(r_sie() | SIE_STIE);
}

uint64 timer_rearm(void)
{
    int hart = mycpuid();
    uint64 deadline = next_deadline[hart];
    uint64 late = r_time() - deadline;
    uint64 elapsed = 0;
    // A stale pending interrupt can arrive before the newly armed deadline.
    if ((int64)late >= 0) {
        elapsed = 1 + late / INTERVAL;
        deadline += elapsed * INTERVAL;
        next_deadline[hart] = deadline;
    }
    set_deadline(deadline);
    return elapsed;
}

void timer_create(void)
{
    spinlock_init(&sleep_lock, "timer sleepers");
    __atomic_store_n(&ticks, 0, __ATOMIC_RELAXED);
}

uint64 timer_get_ticks(void)
{
    return __atomic_load_n(&ticks, __ATOMIC_RELAXED);
}

// The timekeeping hart is the only writer after boot.
void timer_update(uint64 elapsed)
{
    spinlock_acquire(&sleep_lock);
    uint64 before = timer_get_ticks();
    __atomic_store_n(&ticks, before + elapsed, __ATOMIC_RELAXED);
    // Unsigned distances from the same tick remain ordered across wraparound.
    while (sleepers && sleepers->wakeup_tick - before <= elapsed) {
        proc_t *p = sleepers;
        sleepers = p->wait_next;
        p->wait_next = NULL;
        proc_wake_one(p, &sleepers);
    }
    spinlock_release(&sleep_lock);
}

void timer_wait(uint64 ntick)
{
    if (!ntick)
        return;
    proc_t *p = myproc();
    spinlock_acquire(&sleep_lock);
    uint64 now = timer_get_ticks();
    p->wakeup_tick = now + ntick;
    proc_t **link = &sleepers;
    while (*link && (*link)->wakeup_tick - now <= ntick)
        link = &(*link)->wait_next;
    p->wait_next = *link;
    *link = p;
    proc_sleep(&sleepers, &sleep_lock);
    spinlock_release(&sleep_lock);
}
