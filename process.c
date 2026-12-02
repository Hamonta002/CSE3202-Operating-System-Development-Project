#include "types.h"
#include "string.h"
#include "memory.h"
#include "process.h"
#include "scheduler.h"
#include "serial.h"

struct process_entry process_table[NPROC];
int current_pid;
int process_count;

struct queue_entry ready_queue_head;
struct queue_entry ready_queue_tail;
static struct queue_entry queue_nodes[NPROC];

static int ipc_receiver_pid = -1;
static int dummy1_pid = -1;
static int dummy2_pid = -1;
volatile int ipc_send_pending = 0;
volatile int dummies_stopped = 0;
static uint32_t ipc_msg_seq = 0;

void queue_init(void)
{
    int i;

    ready_queue_head.pid = -1;
    ready_queue_head.key = 0x7FFFFFFF;
    ready_queue_head.prev = NULL;
    ready_queue_head.next = &ready_queue_tail;

    ready_queue_tail.pid = -1;
    ready_queue_tail.key = -1;
    ready_queue_tail.prev = &ready_queue_head;
    ready_queue_tail.next = NULL;

    for (i = 0; i < NPROC; i++) {
        queue_nodes[i].pid = i;
        queue_nodes[i].key = 0;
        queue_nodes[i].prev = NULL;
        queue_nodes[i].next = NULL;
    }
}

void ready_remove(int pid)
{
    struct queue_entry *node;

    if (pid < 0 || pid >= NPROC)
        return;

    node = &queue_nodes[pid];
    if (node->prev != NULL && node->next != NULL) {
        node->prev->next = node->next;
        node->next->prev = node->prev;
        node->prev = NULL;
        node->next = NULL;
    }
}

void ready_enqueue(int pid, int prio)
{
    struct queue_entry *node;
    struct queue_entry *curr;
    struct queue_entry *prev;

    if (pid < 0 || pid >= NPROC)
        return;

    ready_remove(pid);

    node = &queue_nodes[pid];
    node->key = prio;

    /* Descending order by priority; equal priorities stay FIFO for round-robin */
    curr = ready_queue_head.next;
    while (curr != &ready_queue_tail && curr->key >= prio) {
        curr = curr->next;
    }

    prev = curr->prev;
    node->next = curr;
    node->prev = prev;
    prev->next = node;
    curr->prev = node;
}

int ready_dequeue(void)
{
    int pid;

    if (ready_is_empty())
        return SYSERR;

    pid = ready_queue_head.next->pid;
    ready_remove(pid);
    return pid;
}

int ready_is_empty(void)
{
    return (ready_queue_head.next == &ready_queue_tail);
}

int ready_first_pid(void)
{
    if (ready_is_empty())
        return SYSERR;
    return ready_queue_head.next->pid;
}

int ready_first_priority(void)
{
    if (ready_is_empty())
        return -1;
    return ready_queue_head.next->key;
}

static int new_pid(void)
{
    static int next_pid = 1;
    int i;

    for (i = 0; i < NPROC; i++) {
        next_pid %= NPROC;
        if (next_pid == NULLPROC) {
            next_pid++;
            continue;
        }
        if (process_table[next_pid].state == PR_STATE_FREE) {
            return next_pid++;
        }
        next_pid++;
    }
    return SYSERR;
}

void dummy1(void)
{
    while (1) {
        if (dummies_stopped) {
            suspend(getpid());
            continue;
        }
        if (ipc_send_pending && ipc_receiver_pid > 0) {
            ipc_send_pending = 0;
            ipc_msg_seq++;
            send(ipc_receiver_pid, ipc_msg_seq);
        }
        serial_putc('a');
        for (volatile int j = 0; j < 500000; j++) {
            if (dummies_stopped)
                break;
            if (ipc_send_pending && ipc_receiver_pid > 0) {
                ipc_send_pending = 0;
                ipc_msg_seq++;
                send(ipc_receiver_pid, ipc_msg_seq);
            }
        }
    }
}

void dummy2(void)
{
    while (1) {
        if (dummies_stopped) {
            suspend(getpid());
            continue;
        }
        serial_putc('b');
        for (volatile int j = 0; j < 500000; j++) {
            if (dummies_stopped)
                break;
        }
    }
}

void dummy3(void)
{
    while (1) {
        uint32_t msg = receive();
        serial_puts("\n[IPC] dummy3 received message #");
        /* Print decimal message number */
        char buf[12];
        int idx = 0;
        uint32_t n = msg;
        if (n == 0) {
            buf[idx++] = '0';
        } else {
            while (n > 0 && idx < 11) {
                buf[idx++] = (char)('0' + (n % 10));
                n /= 10;
            }
        }
        while (idx > 0) {
            serial_putc(buf[--idx]);
        }
        serial_puts(" from dummy1\n");
    }
}

void process_init(void)
{
    int i;

    queue_init();
    for (i = 0; i < NPROC; i++) {
        process_table[i].pid = i;
        process_table[i].state = PR_STATE_FREE;
        process_table[i].priority = 0;
        process_table[i].base_priority = 0;
        process_table[i].wait_ticks = 0;
        process_table[i].sleep_ticks = 0;
        process_table[i].has_msg = FALSE;
    }

    process_count = 1;
    current_pid = NULLPROC;
    process_table[NULLPROC].pid = NULLPROC;
    process_table[NULLPROC].state = PR_STATE_CURRENT;
    process_table[NULLPROC].priority = 0;
    process_table[NULLPROC].base_priority = 0;
    process_table[NULLPROC].wait_ticks = 0;
    process_table[NULLPROC].sleep_ticks = 0;
    process_table[NULLPROC].parent = NULLPROC;
    process_table[NULLPROC].has_msg = FALSE;
    strcpy(process_table[NULLPROC].name, "null");

    dummies_stopped = 0;
    ipc_receiver_pid = create_process(&dummy3, 1024 * 16, 1024 * 16, "dummy3", 35);
    dummy1_pid = create_process(&dummy1, 1024 * 16, 1024 * 16, "dummy1", 30);
    dummy2_pid = create_process(&dummy2, 1024 * 16, 1024 * 16, "dummy2", 10);
}

void userret(void)
{
    kill(getpid());
    for (;;);
}

int create_process(void *func, uint32_t stack_size, uint32_t heap_size, char *name, int priority)
{
    uint32_t im = irq_save();
    int pid;
    uint32_t *sp;
    int i;

    if (priority <= 0 || priority > MAXPRIO) {
        irq_restore(im);
        return SYSERR;
    }

    pid = new_pid();
    if (pid == SYSERR) {
        irq_restore(im);
        return SYSERR;
    }

    sp = new_stack(stack_size);
    process_count++;

    process_table[pid].pid = pid;
    strcpy(process_table[pid].name, name);
    process_table[pid].priority = priority;
    process_table[pid].base_priority = priority;
    process_table[pid].wait_ticks = 0;
    process_table[pid].sleep_ticks = 0;
    process_table[pid].stkbase = (char *)sp;
    process_table[pid].stack_size = (int)stack_size;
    process_table[pid].heap = new_heap(heap_size);
    process_table[pid].heap_size = (int)heap_size;
    process_table[pid].parent = current_pid;
    process_table[pid].msg = 0;
    process_table[pid].has_msg = FALSE;

    *--sp = (uint32_t)userret;
    *--sp = (uint32_t)func;
    *--sp = 0;
    *--sp = 0x202;
    for (i = 0; i < 8; i++)
        *--sp = 0;

    process_table[pid].stkptr = (char *)sp;
    process_table[pid].state = PR_STATE_READY;
    ready_enqueue(pid, priority);

    irq_restore(im);
    return pid;
}

int ready(int pid)
{
    uint32_t im = irq_save();
    struct process_entry *prptr;

    if (isbadpid(pid)) {
        irq_restore(im);
        return SYSERR;
    }

    prptr = &process_table[pid];
    prptr->state = PR_STATE_READY;
    prptr->wait_ticks = 0;
    ready_enqueue(pid, prptr->priority);
    resched();

    irq_restore(im);
    return OK;
}

int suspend(int pid)
{
    uint32_t im = irq_save();
    struct process_entry *prptr;
    int prio;

    if (isbadpid(pid) || pid == NULLPROC) {
        irq_restore(im);
        return SYSERR;
    }

    prptr = &process_table[pid];
    if (prptr->state != PR_STATE_CURRENT && prptr->state != PR_STATE_READY) {
        irq_restore(im);
        return SYSERR;
    }

    if (prptr->state == PR_STATE_READY) {
        ready_remove(pid);
        prptr->state = PR_STATE_SUSP;
    } else {
        prptr->state = PR_STATE_SUSP;
        resched();
    }

    prio = prptr->priority;
    irq_restore(im);
    return prio;
}

int resume(int pid)
{
    uint32_t im = irq_save();
    struct process_entry *prptr;
    int prio;

    if (isbadpid(pid)) {
        irq_restore(im);
        return SYSERR;
    }

    prptr = &process_table[pid];
    if (prptr->state != PR_STATE_SUSP) {
        irq_restore(im);
        return SYSERR;
    }

    prio = prptr->priority;
    ready(pid);

    irq_restore(im);
    return prio;
}

int kill(int pid)
{
    uint32_t im = irq_save();
    struct process_entry *prptr;

    if (isbadpid(pid) || pid == NULLPROC) {
        irq_restore(im);
        return SYSERR;
    }

    prptr = &process_table[pid];
    process_count--;
    send(prptr->parent, (uint32_t)pid);

    switch (prptr->state) {
        case PR_STATE_CURRENT:
            prptr->state = PR_STATE_FREE;
            resched();
            break;
        case PR_STATE_READY:
            ready_remove(pid);
            prptr->state = PR_STATE_FREE;
            break;
        default:
            prptr->state = PR_STATE_FREE;
            break;
    }

    irq_restore(im);
    return OK;
}

int getpid(void)
{
    return current_pid;
}

int getprio(int pid)
{
    uint32_t im = irq_save();
    int prio;

    if (isbadpid(pid)) {
        irq_restore(im);
        return SYSERR;
    }

    prio = process_table[pid].priority;
    irq_restore(im);
    return prio;
}

int chprio(int pid, int newprio)
{
    uint32_t im = irq_save();
    struct process_entry *prptr;
    int oldprio;

    if (isbadpid(pid) || pid == NULLPROC || newprio <= 0 || newprio > MAXPRIO) {
        irq_restore(im);
        return SYSERR;
    }

    prptr = &process_table[pid];
    oldprio = prptr->base_priority;
    prptr->base_priority = newprio;
    prptr->priority = newprio;
    prptr->wait_ticks = 0;

    if (prptr->state == PR_STATE_READY) {
        ready_remove(pid);
        ready_enqueue(pid, newprio);
        resched();
    } else if (prptr->state == PR_STATE_CURRENT) {
        resched();
    }

    irq_restore(im);
    return oldprio;
}

void sleep_ticks(int ticks)
{
    uint32_t im = irq_save();

    if (ticks > 0 && current_pid != NULLPROC) {
        process_table[current_pid].sleep_ticks = ticks;
        process_table[current_pid].state = PR_STATE_SLEEP;
        resched();
    }

    irq_restore(im);
}

void stop_dummies(void)
{
    uint32_t im = irq_save();
    dummies_stopped = 1;
    irq_restore(im);
}

void resume_dummies(void)
{
    uint32_t im = irq_save();
    dummies_stopped = 0;
    resched_cntl(DEFER_START);
    if (dummy1_pid > 0 && process_table[dummy1_pid].state == PR_STATE_SUSP) {
        resume(dummy1_pid);
    }
    if (dummy2_pid > 0 && process_table[dummy2_pid].state == PR_STATE_SUSP) {
        resume(dummy2_pid);
    }
    resched_cntl(DEFER_STOP);
    irq_restore(im);
}

int send(int pid, uint32_t msg)
{
    uint32_t im = irq_save();
    struct process_entry *prptr;

    if (isbadpid(pid)) {
        irq_restore(im);
        return SYSERR;
    }

    prptr = &process_table[pid];
    if (prptr->has_msg) {
        irq_restore(im);
        return SYSERR;
    }

    prptr->msg = msg;
    prptr->has_msg = TRUE;

    if (prptr->state == PR_STATE_RECV) {
        ready(pid);
    }

    irq_restore(im);
    return OK;
}

uint32_t receive(void)
{
    uint32_t im = irq_save();
    struct process_entry *prptr = &process_table[current_pid];
    uint32_t msg;

    if (prptr->has_msg == FALSE) {
        prptr->state = PR_STATE_RECV;
        resched();
    }

    msg = prptr->msg;
    prptr->has_msg = FALSE;
    irq_restore(im);
    return msg;
}

int recvclr(void)
{
    uint32_t im = irq_save();
    struct process_entry *prptr = &process_table[current_pid];
    int msg;

    if (prptr->has_msg == TRUE) {
        msg = (int)prptr->msg;
        prptr->has_msg = FALSE;
    } else {
        msg = OK;
    }

    irq_restore(im);
    return msg;
}