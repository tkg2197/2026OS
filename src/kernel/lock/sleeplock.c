#include "mod.h"
#include "../proc/mod.h"

void sleeplock_init(sleeplock_t *lk, const char *name)
{
    spinlock_init(&lk->lock, name);
    lk->locked = 0;
    lk->pid = 0;
    lk->head = lk->tail = NULL;
    lk->name = name;
}

bool sleeplock_holding(sleeplock_t *lk)
{
    proc_t *p = myproc();
    spinlock_acquire(&lk->lock);
    bool owned = p && lk->locked && lk->pid == p->pid;
    spinlock_release(&lk->lock);
    return owned;
}

void sleeplock_acquire(sleeplock_t *lk)
{
    proc_t *p = myproc();
    assert(p != NULL, "sleeplock_acquire: no process");
    spinlock_acquire(&lk->lock);
    assert(!lk->locked || lk->pid != p->pid, "recursive sleeplock acquire");
    if (lk->locked) {
        p->wait_next = NULL;
        if (lk->tail)
            lk->tail->wait_next = p;
        else
            lk->head = p;
        lk->tail = p;
        do {
            proc_sleep(lk, &lk->lock);
        } while (lk->pid != p->pid);
    } else {
        lk->locked = 1;
        lk->pid = p->pid;
    }
    spinlock_release(&lk->lock);
}

void sleeplock_release(sleeplock_t *lk)
{
    proc_t *p = myproc();
    spinlock_acquire(&lk->lock);
    assert(p && lk->locked && lk->pid == p->pid, "sleeplock release by non-owner");
    proc_t *next = lk->head;
    if (next) {
        lk->head = next->wait_next;
        if (!lk->head)
            lk->tail = NULL;
        next->wait_next = NULL;
        // Hand off ownership under the condition lock so newcomers cannot barge.
        lk->pid = next->pid;
        proc_wake_one(next, lk);
    } else {
        lk->locked = 0;
        lk->pid = 0;
    }
    spinlock_release(&lk->lock);
}
