/**
 * host_crash.c - tells in the log where the program has crashed on the PlayStation 5
 * Rockstar Presents Table Tennis
 *
 * Not part of the original game. There are no names of functions on the console. The log has addresses relative to
 * main; add them to the address of main in the program that the linker made, and ask llvm-symbolizer.
 */
#include "platform/platform.h"

#if TT_PLATFORM_PS5

#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv);

static bool IsStack(uintptr_t frame, uintptr_t last)
{
    return frame > last && frame - last < 0x800000 && (frame & 7) == 0;
}

static void Report(int signalNumber, siginfo_t* info, void* context)
{
    /* As in FreeBSD, but 0x40 bytes after the start. */
    enum { kFramePointer = (0x40 + 0x48) / 8, kInstruction = (0x40 + 0xA0) / 8 };
    const uintptr_t* const registers = (const uintptr_t*)context;
    char text[128];
    int length = snprintf(text, sizeof(text), "[host] crash: signal %d, address %p\n[host]   main%+lld\n", signalNumber,
                          info->si_addr, (long long)((intptr_t)registers[kInstruction] - (intptr_t)&main));
    (void)!write(fileno(stderr), text, (size_t)length);
    /* The program is built with frame pointers. */
    uintptr_t last = registers[kFramePointer] - 8;
    for (uintptr_t frame = registers[kFramePointer]; frame > 0xFFFF && IsStack(frame, last);) {
        const uintptr_t* const words = (const uintptr_t*)frame;
        length = snprintf(text, sizeof(text), "[host]   main%+lld\n", (long long)((intptr_t)words[1] - (intptr_t)&main));
        (void)!write(fileno(stderr), text, (size_t)length);
        last = frame;
        frame = words[0];
    }
    /* The signal comes again and then has its normal effect: the console closes the program and writes its own report. */
}

__attribute__((constructor)) static void InstallReport(void)
{
    static uint8_t stack[0x10000];      /* the normal one may be full */
    const stack_t alternate = { .ss_sp = stack, .ss_size = sizeof(stack) };
    sigaltstack(&alternate, NULL);

    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = Report;
    action.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_ONSTACK;
    const int signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGTRAP, SIGABRT, SIGFPE, SIGSYS };
    for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); ++i) {
        sigaction(signals[i], &action, NULL);
    }
}

#endif
