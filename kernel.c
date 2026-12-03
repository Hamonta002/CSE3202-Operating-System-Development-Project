#include "types.h"
#include "serial.h"
#include "scheduler.h"
#include "process.h"
#include "memory.h"
#include <string.h>

#define MAX_INPUT 128

char *str(int n) {
    static char s[12];
    int i = 11, neg = n < 0;

    if (neg) n = -n;
    do { s[--i] = '0' + n % 10; } while (n /= 10);
    if (neg) s[--i] = '-';

    return s + i;
}

void ps(){
    serial_puts("Process List \n");
    for (int i = 0; i < NPROC; i++) {
        if (process_table[i].state != PR_STATE_FREE) {
            if (i >= 10) serial_putc('0' + i / 10);
            serial_putc('0' + i % 10);
            serial_puts("  ");
            serial_puts(process_table[i].name);
            serial_puts("\n");
        }
    }

    exit_process();
}

volatile int count = 0;
volatile int counter_pid = 0;
void counter_start(){
    count = 0;
    counter_pid = getpid();
    while(1){
        count++;
        for(int i=0; i<50000; i++);
    }
}
void counter_print(){
    serial_puts("Count: ");
    serial_puts(str(count));
    serial_puts("\n");
    exit_process();
}
void counter_exit(){
    kill(counter_pid);
    exit_process();
}

static void try_exec(char* cmd){
    if(strcmp(cmd, "ps") == 0){
        create_process(&ps, 1024, 1024, "ps", 100);
    }
    if(strcmp(cmd, "counter_start") == 0){
        create_process(&counter_start, 1024, 1024, "counter_start", 100);
    }
    if(strcmp(cmd, "counter_print") == 0){
        create_process(&counter_print, 1024, 1024, "counter_print", 100);
    }
    if(strcmp(cmd, "counter_exit") == 0){
        create_process(&counter_exit, 1024, 1024, "counter_exit", 100);
    }
}

static void shell_process(void) {
    char input[MAX_INPUT];
    int pos = 0;
    serial_puts("> ");

    while (1) {
        if (!serial_available()) {
            yield();
            continue;
        }

        char c = serial_getc();
        if (c == '\r' || c == '\n') {
            input[pos] = '\0';
            serial_puts("\n");

            if (pos > 0) {
                try_exec(input);
            }

            pos = 0;
            serial_puts("> ");
        }
        else if ((c == '\b' || c == 0x7F) && pos > 0) {
            pos--;
            serial_puts("\b \b");
        }
        else if (c >= 32 && c < 127 && pos < MAX_INPUT - 1) {
            input[pos++] = c;
            serial_putc(c);
        }
    }
}

void kmain(void) {
    serial_init();
    memory_init();
    process_init();

    create_process(&shell_process, 1024 * 16, 1024 * 16, "shell", 25);

    scheduler_init();
    yield();

    for (;;) {
        __asm__ volatile ("hlt");
    }
}