#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>
static volatile uint32_t *uart;
static void putc_uart(char c) { while (uart[6] & (1u << 5)) {} uart[0] = (uint8_t)c; }
static void puts_uart(const char *s) { while (*s) putc_uart(*s++); }
int main(void) {
    mkdir("/dev", 0755); mkdir("/proc", 0555); mkdir("/sys", 0555);
    mount("proc", "/proc", "proc", 0, 0); mount("sysfs", "/sys", "sysfs", 0, 0);
    mknod("/dev/mem", S_IFCHR|0600, makedev(1,1));
    int mem = open("/dev/mem", O_RDWR|O_SYNC);
    if (mem < 0) { puts_uart("RASPI5: /dev/mem open failed\n"); for(;;) pause(); }
    uart = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, mem, 0x7d001000);
    if (uart == MAP_FAILED) { puts_uart("RASPI5: uart mmap failed\n"); for(;;) pause(); }
    int in[2], out[2]; pipe(in); pipe(out);
    pid_t pid = fork();
    if (pid == 0) {
        dup2(in[0],0); dup2(out[1],1); dup2(out[1],2);
        close(in[1]); close(out[0]);
        setenv("PATH","/bin:/sbin:/usr/bin:/usr/sbin",1); setenv("PS1","hexwitch-raspi5 # ",1);
        execl("/bin/sh","sh","-i",NULL);
        _exit(127);
    }
    close(in[0]); close(out[1]);
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    puts_uart("\n六角 RPi5 minimal rootfs: Linux 4x Cortex-A76 + busybox shell ready\n");
    puts_uart("Try: uname -a; cat /proc/cpuinfo\n");
    for (;;) {
        if (!(uart[6] & (1u << 4))) { char c = (char)uart[0]; if (c == '\r') c = '\n'; putc_uart(c); if (write(in[1], &c, 1) < 0) break; }
        char buf[256]; ssize_t n = read(out[0], buf, sizeof(buf));
        if (n > 0) { for (ssize_t i=0;i<n;i++) putc_uart(buf[i]); }
        usleep(1000);
    }
    return 0;
}
