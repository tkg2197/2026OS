#include "mod.h"

// Each deadline is accessed only by its own hart with timer interrupts masked.
static uint64 next_deadline[NCPU];
static uint64 ticks;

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
    __atomic_store_n(&ticks, 0, __ATOMIC_RELAXED);
}

uint64 timer_get_ticks(void)
{
    return __atomic_load_n(&ticks, __ATOMIC_RELAXED);
}

// The timekeeping hart is the only writer after boot.
void timer_update(uint64 elapsed)
{
    __atomic_store_n(&ticks, timer_get_ticks() + elapsed, __ATOMIC_RELAXED);
    proc_wakeup(&ticks);
}

void timer_wait(uint64 ntick)
{
    proc_t *p = myproc();
    // The waker takes this same lock when inspecting p->state. A tick
    // between the predicate check and swtch cannot be missed.
    spinlock_acquire(&p->lk);
    uint64 start = timer_get_ticks();
    while (timer_get_ticks() - start < ntick)
        proc_sleep_locked(p, &ticks);
    spinlock_release(&p->lk);
}
