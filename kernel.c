/* kernel.c - Main kernel with null process */
#include "types.h"
#include "serial.h"
#include "string.h"
//---------------------
#include "scheduler.h"
#include "process.h"
#include "memory.h"

#define MAX_INPUT 128

static void shell_process(void) {
    char input[MAX_INPUT];
    int pos = 0;

    serial_puts("kacchiOS> ");

    while (1) {
        if (!serial_available()) {
            if (dummies_stopped) {
                /* Yield CPU completely via sleep so NULLPROC (PID 0) can run */
                sleep_ticks(50);
            } else {
                yield();
            }
            continue;
        }

        char c = serial_getc();

        /* Handle Enter key */
        if (c == '\r' || c == '\n') {
            input[pos] = '\0';
            if (!dummies_stopped) {
                serial_puts("\n");
            }

            if (pos > 0) {
                if (dummies_stopped) {
                    if (strcmp(input, "start") == 0 || strcmp(input, "resume") == 0) {
                        serial_puts("\n[Shell] Resuming dummy1 and dummy2...\n");
                        resume_dummies();
                    }
                } else {
                    if (strcmp(input, "stop") == 0) {
                        stop_dummies();
                    } else if (strcmp(input, "send") == 0) {
                        serial_puts("[Shell] Requesting dummy1 to send IPC...\n");
                        ipc_send_pending = 1;
                    } else {
                        serial_puts("You typed: ");
                        serial_puts(input);
                        serial_puts("\n");
                    }
                }
            }
            pos = 0;
            if (!dummies_stopped) {
                serial_puts("kacchiOS> ");
            }
        }
        /* Handle Backspace */
        else if ((c == '\b' || c == 0x7F) && pos > 0) {
            pos--;
            if (!dummies_stopped) {
                serial_puts("\b \b");
            }
        }
        /* Handle normal characters */
        else if (c >= 32 && c < 127 && pos < MAX_INPUT - 1) {
            input[pos++] = c;
            if (!dummies_stopped) {
                serial_putc(c);
            }
        }
    }
}

void kmain(void) {
    /* Initialize hardware */
    serial_init();

    memory_init();
    process_init();

    /* Print welcome message before enabling preemptive scheduling */
    serial_puts("\n");
    serial_puts("========================================\n");
    serial_puts("    kacchiOS - Minimal Baremetal OS\n");
    serial_puts("========================================\n");
    serial_puts("Hello from kacchiOS!\n");
    serial_puts("Running null process (PID 0) + Aging demo...\n");
    serial_puts("Commands: 'send', 'stop', 'start'/'resume'\n\n");

    /* Run interactive shell as a user process so PID 0 stays the idle null process */
    create_process(&shell_process, 1024 * 16, 1024 * 16, "shell", 25);

    scheduler_init();
    yield();

    /* Null process idle loop (runs only when no higher-priority process is ready) */
    for (;;) {
        if (dummies_stopped) {
            serial_puts("[NULLPROC] Idle...\n");
            for (volatile int j = 0; j < 4000000; j++) {
                if (!dummies_stopped)
                    break;
            }
        }
        __asm__ volatile ("hlt");
    }
}