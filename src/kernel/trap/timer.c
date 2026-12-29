#include "mod.h"

// Each deadline is accessed only by its own hart with timer interrupts masked.
static uint64 next_deadline[NCPU];
static uint64 ticks;

static void set_deadline(int hart, uint64 deadline)
{
    next_deadline[hart] = deadline;
    if (sbi_set_timer(deadline).error != SBI_SUCCESS)
        panic("sbi_set_timer");
}

void timer_init(void)
{
    set_deadline(mycpuid(), r_time() + INTERVAL);
    w_sie(r_sie() | SIE_STIE);
}

uint64 timer_rearm(void)
{
    int hart = mycpuid();
    uint64 deadline = next_deadline[hart];
    uint64 late = r_time() - deadline;
    // A stale pending interrupt can arrive before the newly armed deadline.
    uint64 elapsed = (int64)late < 0 ? 0 : 1 + late / INTERVAL;
    set_deadline(hart, deadline + elapsed * INTERVAL);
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
}
