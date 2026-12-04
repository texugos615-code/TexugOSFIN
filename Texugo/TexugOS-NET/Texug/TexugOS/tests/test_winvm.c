#define _POSIX_C_SOURCE 200809L
/* Harness de host para o WinVM: executa um .exe e imprime o resultado.
 *   test_winvm PROG.exe [--input TEXTO] [--mem BYTES] [--limit N]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../winvm/winvm.h"

static char output[1 << 16];
static size_t output_len;
static const char *input_text = "";
static size_t input_pos;

static void *h_alloc(void *c, uint32_t n) { (void)c; return malloc(n); }
static void h_release(void *c, void *p) { (void)c; free(p); }
static void h_putc(void *c, char ch)
{
    (void)c;
    if (output_len < sizeof(output) - 1) {
        output[output_len++] = ch;
    }
}
static int h_getc(void *c)
{
    (void)c;
    return input_text[input_pos] ? (unsigned char)input_text[input_pos++] : -2;
}
static uint32_t h_ms(void *c)
{
    struct timespec ts;

    (void)c;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static int h_gui_open(void *c, const char *title, uint32_t width,
                      uint32_t height)
{
    (void)c;
    (void)title;
    (void)width;
    (void)height;
    return 1;
}

int main(int argc, char **argv)
{
    struct winvm_host host = {0};
    struct winvm_result res;
    FILE *f;
    uint8_t *buf;
    long size;
    int i;

    if (argc < 2) {
        fprintf(stderr, "uso: %s PROG.exe\n", argv[0]);
        return 2;
    }
    for (i = 2; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--input")) input_text = argv[i + 1];
        else if (!strcmp(argv[i], "--mem")) host.memory_bytes = (uint32_t)strtoul(argv[i + 1], 0, 0);
        else if (!strcmp(argv[i], "--limit")) host.instruction_limit = (uint32_t)strtoul(argv[i + 1], 0, 0);
    }
    f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 2; }
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)size);
    if (fread(buf, 1, (size_t)size, f) != (size_t)size) return 2;
    fclose(f);

    host.alloc = h_alloc;
    host.release = h_release;
    host.putc = h_putc;
    host.getc = h_getc;
    host.milliseconds = h_ms;
    host.gui_open = h_gui_open;
    winvm_run(buf, (uint32_t)size, "prog.exe", &host, &res);
    printf("STATUS=%d EXIT=%u MSG=%s BASE=0x%x INSN=%llu EIP=0x%x ADDR=0x%x\n",
           res.status, res.exit_code, res.message, res.image_base,
           (unsigned long long)res.instructions, res.fault_eip, res.fault_address);
    printf("---OUTPUT---\n");
    fwrite(output, 1, output_len, stdout);
    free(buf);
    return 0;
}