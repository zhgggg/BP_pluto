/*
 * PlutoSDR POCSAG transmitter for Motorola Advisor / Chinese pagers.
 *
 * This program builds a POCSAG alpha message, optionally converts UTF-8 text
 * into the 7-bit GB2312 pager payload used by many Chinese pagers, then sends
 * a continuous-phase 2-FSK baseband stream to ADALM-Pluto through libiio.
 *
 * Build without libiio for conversion/codeword dry-runs:
 *   cc -DNO_LIBIIO -o pluto_pocsag_tx src/pluto_pocsag_tx.c -lm
 */

#define _CRT_SECURE_NO_WARNINGS

#include <ctype.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#else
#include <errno.h>
#include <iconv.h>
#include <time.h>
#endif

#ifndef NO_LIBIIO
#include <iio.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define POCSAG_SYNC_WORD 0x7CD215D8u
#define POCSAG_IDLE_WORD 0x7A89C197u
#define POCSAG_BCH_POLY 0xED200000u

#define PAGER_SI_ASCII 0x0Fu
#define PAGER_SO_CHINESE 0x0Eu

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} byte_vec_t;

typedef struct {
    uint32_t *data;
    size_t len;
    size_t cap;
} word_vec_t;

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} bit_vec_t;

typedef struct {
    char *uri;
    char *message;
    char *message_file;
    uint64_t frequency_hz;
    uint32_t capcode;
    int capcode_set;
    int function_bits;
    int repeats;
    int baud;
    int preamble_bits;
    uint64_t sample_rate;
    uint64_t rf_bandwidth;
    double deviation_hz;
    double gain_db;
    double test_tone_hz;
    int amplitude;
    int invert;
    int dry_run;
    int raw7;
    int test_tone;
    int start_chinese;
    int tail_ms;
    int hold_ms;
    size_t buffer_samples;
} options_t;

static void print_usage(const char *argv0)
{
    printf("Usage:\n");
    printf("  %s --message TEXT [options]\n", argv0);
    printf("  %s --dry-run --message \"民航CAAC局\" [options]\n", argv0);
    printf("\nRequired for RF transmission:\n");
    printf("  --freq HZ              Pager RF frequency in Hz, default 150725000\n");
    printf("  --capcode N            POCSAG RIC/capcode, decimal, default 0103858\n");
    printf("  --message TEXT         UTF-8 message text\n");
    printf("  --msg-file PATH        Read UTF-8 message from file instead\n");
    printf("\nPOCSAG options:\n");
    printf("  --baud N               Symbol rate, default 1200\n");
    printf("  --function N           Function bits 0..3, default 3\n");
    printf("  --repeat N             Repeat call count, default 1\n");
    printf("  --preamble-bits N      Alternating preamble bits, default 576\n");
    printf("  --raw7                 Send input bytes as already converted 7-bit alpha\n");
    printf("  --start-mode cn|ascii  Pager initial text mode, default cn\n");
    printf("\nPluto/libiio options:\n");
    printf("  --uri URI              IIO context URI, default usb:\n");
    printf("  --sample-rate HZ       Baseband sample rate, default 1000000\n");
    printf("  --deviation HZ         FSK deviation, default 4500\n");
    printf("  --rf-bandwidth HZ      AD9361 TX RF bandwidth, default 200000\n");
    printf("  --gain DB              TX hardware gain in dB, default -30\n");
    printf("  --amplitude N          I/Q amplitude 1..32767, default 8192\n");
    printf("  --invert               Invert FSK bit polarity\n");
    printf("  --tail-ms N            Zero tail after message, default 100\n");
    printf("  --hold-ms N            Keep cyclic TX active this long; 0 = one burst time + 1000 ms, default 0\n");
    printf("  --buffer-samples N     IIO TX buffer samples; 0 = auto single burst, default 0\n");
    printf("  --test-tone HZ         Send a continuous complex tone at baseband offset HZ\n");
    printf("\nOther:\n");
    printf("  --dry-run              Build and print payload/codewords only; no RF output\n");
    printf("  --help                 Show this help\n");
}

static void *xrealloc(void *ptr, size_t size)
{
    void *p = realloc(ptr, size);
    if (!p) {
        fprintf(stderr, "Out of memory allocating %zu bytes\n", size);
        exit(2);
    }
    return p;
}

static char *xstrdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (!p) {
        fprintf(stderr, "Out of memory allocating %zu bytes\n", n);
        exit(2);
    }
    memcpy(p, s, n);
    return p;
}

static int byte_vec_reserve(byte_vec_t *v, size_t need)
{
    if (need <= v->cap)
        return 0;
    size_t ncap = v->cap ? v->cap * 2 : 64;
    while (ncap < need)
        ncap *= 2;
    v->data = (uint8_t *)xrealloc(v->data, ncap);
    v->cap = ncap;
    return 0;
}

static int byte_vec_push(byte_vec_t *v, uint8_t b)
{
    byte_vec_reserve(v, v->len + 1);
    v->data[v->len++] = b;
    return 0;
}

static int byte_vec_append(byte_vec_t *v, const uint8_t *data, size_t len)
{
    byte_vec_reserve(v, v->len + len);
    memcpy(v->data + v->len, data, len);
    v->len += len;
    return 0;
}

static int word_vec_push(word_vec_t *v, uint32_t w)
{
    if (v->len + 1 > v->cap) {
        size_t ncap = v->cap ? v->cap * 2 : 64;
        v->data = (uint32_t *)xrealloc(v->data, ncap * sizeof(uint32_t));
        v->cap = ncap;
    }
    v->data[v->len++] = w;
    return 0;
}

static int bit_vec_push(bit_vec_t *v, uint8_t bit)
{
    if (v->len + 1 > v->cap) {
        size_t ncap = v->cap ? v->cap * 2 : 1024;
        v->data = (uint8_t *)xrealloc(v->data, ncap);
        v->cap = ncap;
    }
    v->data[v->len++] = bit ? 1u : 0u;
    return 0;
}

static void byte_vec_free(byte_vec_t *v)
{
    free(v->data);
    v->data = NULL;
    v->len = 0;
    v->cap = 0;
}

static void word_vec_free(word_vec_t *v)
{
    free(v->data);
    v->data = NULL;
    v->len = 0;
    v->cap = 0;
}

static void bit_vec_free(bit_vec_t *v)
{
    free(v->data);
    v->data = NULL;
    v->len = 0;
    v->cap = 0;
}

static int parse_u64(const char *s, uint64_t *out)
{
    char *end = NULL;
    unsigned long long v;
    if (!s || !*s)
        return -1;
    v = strtoull(s, &end, 10);
    if (*end != '\0')
        return -1;
    *out = (uint64_t)v;
    return 0;
}

static int parse_i32(const char *s, int *out)
{
    char *end = NULL;
    long v;
    if (!s || !*s)
        return -1;
    v = strtol(s, &end, 10);
    if (*end != '\0' || v < INT_MIN || v > INT_MAX)
        return -1;
    *out = (int)v;
    return 0;
}

static int parse_double(const char *s, double *out)
{
    char *end = NULL;
    double v;
    if (!s || !*s)
        return -1;
    v = strtod(s, &end);
    if (*end != '\0')
        return -1;
    *out = v;
    return 0;
}

static const char *next_value(int argc, char **argv, int *i, const char *opt)
{
    if (*i + 1 >= argc) {
        fprintf(stderr, "%s requires a value\n", opt);
        exit(2);
    }
    (*i)++;
    return argv[*i];
}

static const char *inline_or_next(int argc, char **argv, int *i, const char *arg, const char *opt)
{
    size_t n = strlen(opt);
    if (strncmp(arg, opt, n) == 0 && arg[n] == '=')
        return arg + n + 1;
    return next_value(argc, argv, i, opt);
}

static int is_option_with_value(const char *arg, const char *opt)
{
    size_t n = strlen(opt);
    return strcmp(arg, opt) == 0 || (strncmp(arg, opt, n) == 0 && arg[n] == '=');
}

static void init_options(options_t *o)
{
    memset(o, 0, sizeof(*o));
    o->uri = xstrdup("usb:");
    o->frequency_hz = 150725000;
    o->capcode = 103858;
    o->capcode_set = 1;
    o->function_bits = 3;
    o->repeats = 1;
    o->baud = 1200;
    o->preamble_bits = 576;
    o->sample_rate = 1000000;
    o->rf_bandwidth = 200000;
    o->deviation_hz = 4500.0;
    o->gain_db = -30.0;
    o->test_tone_hz = 0.0;
    o->amplitude = 8192;
    o->invert = 0;
    o->dry_run = 0;
    o->raw7 = 0;
    o->test_tone = 0;
    o->start_chinese = 1;
    o->tail_ms = 100;
    o->hold_ms = 0;
    o->buffer_samples = 0;
}

static void free_options(options_t *o)
{
    free(o->uri);
    free(o->message);
    free(o->message_file);
}

static void parse_args(int argc, char **argv, options_t *o)
{
    int i;
    init_options(o);
    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *v = NULL;
        if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            print_usage(argv[0]);
            exit(0);
        } else if (strcmp(arg, "--dry-run") == 0) {
            o->dry_run = 1;
        } else if (strcmp(arg, "--invert") == 0) {
            o->invert = 1;
        } else if (strcmp(arg, "--raw7") == 0) {
            o->raw7 = 1;
        } else if (is_option_with_value(arg, "--uri")) {
            v = inline_or_next(argc, argv, &i, arg, "--uri");
            free(o->uri);
            o->uri = xstrdup(v);
        } else if (is_option_with_value(arg, "--message")) {
            v = inline_or_next(argc, argv, &i, arg, "--message");
            free(o->message);
            o->message = xstrdup(v);
        } else if (is_option_with_value(arg, "--msg-file")) {
            v = inline_or_next(argc, argv, &i, arg, "--msg-file");
            free(o->message_file);
            o->message_file = xstrdup(v);
        } else if (is_option_with_value(arg, "--freq")) {
            v = inline_or_next(argc, argv, &i, arg, "--freq");
            if (parse_u64(v, &o->frequency_hz) != 0) {
                fprintf(stderr, "Invalid --freq: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--capcode")) {
            uint64_t cap = 0;
            v = inline_or_next(argc, argv, &i, arg, "--capcode");
            if (parse_u64(v, &cap) != 0 || cap > 0x1FFFFFu) {
                fprintf(stderr, "Invalid --capcode: %s (must be 0..2097151)\n", v);
                exit(2);
            }
            o->capcode = (uint32_t)cap;
            o->capcode_set = 1;
        } else if (is_option_with_value(arg, "--baud")) {
            v = inline_or_next(argc, argv, &i, arg, "--baud");
            if (parse_i32(v, &o->baud) != 0 || o->baud <= 0) {
                fprintf(stderr, "Invalid --baud: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--function")) {
            v = inline_or_next(argc, argv, &i, arg, "--function");
            if (parse_i32(v, &o->function_bits) != 0 || o->function_bits < 0 || o->function_bits > 3) {
                fprintf(stderr, "Invalid --function: %s (must be 0..3)\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--repeat")) {
            v = inline_or_next(argc, argv, &i, arg, "--repeat");
            if (parse_i32(v, &o->repeats) != 0 || o->repeats <= 0) {
                fprintf(stderr, "Invalid --repeat: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--preamble-bits")) {
            v = inline_or_next(argc, argv, &i, arg, "--preamble-bits");
            if (parse_i32(v, &o->preamble_bits) != 0 || o->preamble_bits < 32) {
                fprintf(stderr, "Invalid --preamble-bits: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--sample-rate")) {
            v = inline_or_next(argc, argv, &i, arg, "--sample-rate");
            if (parse_u64(v, &o->sample_rate) != 0 || o->sample_rate < 65000) {
                fprintf(stderr, "Invalid --sample-rate: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--rf-bandwidth")) {
            v = inline_or_next(argc, argv, &i, arg, "--rf-bandwidth");
            if (parse_u64(v, &o->rf_bandwidth) != 0 || o->rf_bandwidth == 0) {
                fprintf(stderr, "Invalid --rf-bandwidth: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--deviation")) {
            v = inline_or_next(argc, argv, &i, arg, "--deviation");
            if (parse_double(v, &o->deviation_hz) != 0 || o->deviation_hz <= 0.0) {
                fprintf(stderr, "Invalid --deviation: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--gain")) {
            v = inline_or_next(argc, argv, &i, arg, "--gain");
            if (parse_double(v, &o->gain_db) != 0) {
                fprintf(stderr, "Invalid --gain: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--test-tone")) {
            v = inline_or_next(argc, argv, &i, arg, "--test-tone");
            if (parse_double(v, &o->test_tone_hz) != 0) {
                fprintf(stderr, "Invalid --test-tone: %s\n", v);
                exit(2);
            }
            o->test_tone = 1;
        } else if (is_option_with_value(arg, "--amplitude")) {
            v = inline_or_next(argc, argv, &i, arg, "--amplitude");
            if (parse_i32(v, &o->amplitude) != 0 || o->amplitude <= 0 || o->amplitude > 32767) {
                fprintf(stderr, "Invalid --amplitude: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--tail-ms")) {
            v = inline_or_next(argc, argv, &i, arg, "--tail-ms");
            if (parse_i32(v, &o->tail_ms) != 0 || o->tail_ms < 0) {
                fprintf(stderr, "Invalid --tail-ms: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--hold-ms")) {
            v = inline_or_next(argc, argv, &i, arg, "--hold-ms");
            if (parse_i32(v, &o->hold_ms) != 0 || o->hold_ms < 0) {
                fprintf(stderr, "Invalid --hold-ms: %s\n", v);
                exit(2);
            }
        } else if (is_option_with_value(arg, "--buffer-samples")) {
            uint64_t bs = 0;
            v = inline_or_next(argc, argv, &i, arg, "--buffer-samples");
            if (parse_u64(v, &bs) != 0 || bs > 32000000) {
                fprintf(stderr, "Invalid --buffer-samples: %s (use 0 or 128..32000000)\n", v);
                exit(2);
            }
            if (bs != 0 && bs < 128) {
                fprintf(stderr, "Invalid --buffer-samples: %s (use 0 or 128..32000000)\n", v);
                exit(2);
            }
            o->buffer_samples = (size_t)bs;
        } else if (is_option_with_value(arg, "--start-mode")) {
            v = inline_or_next(argc, argv, &i, arg, "--start-mode");
            if (strcmp(v, "cn") == 0 || strcmp(v, "chinese") == 0) {
                o->start_chinese = 1;
            } else if (strcmp(v, "ascii") == 0 || strcmp(v, "en") == 0) {
                o->start_chinese = 0;
            } else {
                fprintf(stderr, "Invalid --start-mode: %s (use cn or ascii)\n", v);
                exit(2);
            }
        } else {
            fprintf(stderr, "Unknown option: %s\n", arg);
            print_usage(argv[0]);
            exit(2);
        }
    }

    if (o->frequency_hz == 0) {
        fprintf(stderr, "--freq must be greater than 0\n");
        exit(2);
    }
}

static char *read_file_all(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *buf;
    long n;
    if (!f) {
        fprintf(stderr, "Failed to open %s\n", path);
        exit(2);
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fprintf(stderr, "Failed to seek %s\n", path);
        fclose(f);
        exit(2);
    }
    n = ftell(f);
    if (n < 0) {
        fprintf(stderr, "Failed to tell %s\n", path);
        fclose(f);
        exit(2);
    }
    rewind(f);
    buf = (char *)malloc((size_t)n + 1);
    if (!buf) {
        fprintf(stderr, "Out of memory reading %s\n", path);
        fclose(f);
        exit(2);
    }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        fprintf(stderr, "Failed to read %s\n", path);
        fclose(f);
        free(buf);
        exit(2);
    }
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static char *read_stdin_all(void)
{
    byte_vec_t v = {0};
    int c;
    while ((c = fgetc(stdin)) != EOF)
        byte_vec_push(&v, (uint8_t)c);
    byte_vec_push(&v, 0);
    return (char *)v.data;
}

static void strip_one_trailing_newline(char *s)
{
    size_t n = strlen(s);
    if (n && s[n - 1] == '\n') {
        s[n - 1] = '\0';
        n--;
    }
    if (n && s[n - 1] == '\r')
        s[n - 1] = '\0';
}

#ifdef _WIN32
static int utf8_to_gb2312_bytes(const char *utf8, byte_vec_t *out, char *err, size_t errcap)
{
    int wlen;
    int blen;
    wchar_t *wbuf = NULL;
    char *gb = NULL;
    BOOL used_default = FALSE;

    wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, NULL, 0);
    if (wlen <= 0) {
        snprintf(err, errcap, "input is not valid UTF-8");
        return -1;
    }
    wbuf = (wchar_t *)calloc((size_t)wlen, sizeof(wchar_t));
    if (!wbuf) {
        snprintf(err, errcap, "out of memory");
        return -1;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wbuf, wlen) <= 0) {
        free(wbuf);
        snprintf(err, errcap, "failed to decode UTF-8");
        return -1;
    }

    blen = WideCharToMultiByte(936, WC_NO_BEST_FIT_CHARS, wbuf, -1, NULL, 0, NULL, &used_default);
    if (blen <= 0 || used_default) {
        free(wbuf);
        snprintf(err, errcap, "message contains characters not representable in GB2312/CP936");
        return -1;
    }
    gb = (char *)malloc((size_t)blen);
    if (!gb) {
        free(wbuf);
        snprintf(err, errcap, "out of memory");
        return -1;
    }
    used_default = FALSE;
    if (WideCharToMultiByte(936, WC_NO_BEST_FIT_CHARS, wbuf, -1, gb, blen, NULL, &used_default) <= 0 || used_default) {
        free(wbuf);
        free(gb);
        snprintf(err, errcap, "failed to encode GB2312/CP936");
        return -1;
    }
    free(wbuf);
    if (blen > 0)
        byte_vec_append(out, (const uint8_t *)gb, (size_t)blen - 1);
    free(gb);
    return 0;
}
#else
static int utf8_to_gb2312_bytes(const char *utf8, byte_vec_t *out, char *err, size_t errcap)
{
    iconv_t cd;
    size_t inleft = strlen(utf8);
    size_t outcap = inleft * 2 + 32;
    char *inbuf = (char *)utf8;
    char *tmp = NULL;
    char *outp = NULL;
    size_t outleft;

    cd = iconv_open("GB2312", "UTF-8");
    if (cd == (iconv_t)-1) {
        snprintf(err, errcap, "iconv_open(GB2312, UTF-8) failed");
        return -1;
    }

    tmp = (char *)malloc(outcap);
    if (!tmp) {
        iconv_close(cd);
        snprintf(err, errcap, "out of memory");
        return -1;
    }
    outp = tmp;
    outleft = outcap;

    while (inleft > 0) {
        size_t r = iconv(cd, &inbuf, &inleft, &outp, &outleft);
        if (r != (size_t)-1)
            break;
        if (errno == E2BIG) {
            size_t used = (size_t)(outp - tmp);
            outcap *= 2;
            tmp = (char *)xrealloc(tmp, outcap);
            outp = tmp + used;
            outleft = outcap - used;
            continue;
        }
        free(tmp);
        iconv_close(cd);
        snprintf(err, errcap, "message contains invalid UTF-8 or characters outside GB2312");
        return -1;
    }

    byte_vec_append(out, (const uint8_t *)tmp, (size_t)(outp - tmp));
    free(tmp);
    iconv_close(cd);
    return 0;
}
#endif

static int is_gb2312_pair(uint8_t a, uint8_t b)
{
    return a >= 0xA1u && a <= 0xF7u && b >= 0xA1u && b <= 0xFEu;
}

static int build_pager_payload(const char *utf8, const options_t *opt, byte_vec_t *payload, char *err, size_t errcap)
{
    byte_vec_t gb = {0};
    int mode_chinese = opt->start_chinese;
    size_t i;

    if (opt->raw7) {
        const unsigned char *p = (const unsigned char *)utf8;
        while (*p) {
            if (*p & 0x80u) {
                snprintf(err, errcap, "--raw7 accepts only bytes below 0x80");
                return -1;
            }
            byte_vec_push(payload, (uint8_t)(*p & 0x7Fu));
            p++;
        }
        return 0;
    }

    if (utf8_to_gb2312_bytes(utf8, &gb, err, errcap) != 0)
        return -1;

    for (i = 0; i < gb.len;) {
        uint8_t b = gb.data[i];
        if (b < 0x80u) {
            if (mode_chinese) {
                byte_vec_push(payload, PAGER_SI_ASCII);
                mode_chinese = 0;
            }
            byte_vec_push(payload, b & 0x7Fu);
            i++;
        } else {
            if (i + 1 >= gb.len) {
                snprintf(err, errcap, "truncated GB2312 byte sequence near offset %zu", i);
                byte_vec_free(&gb);
                return -1;
            }
            if (!is_gb2312_pair(gb.data[i], gb.data[i + 1])) {
                snprintf(err, errcap,
                         "byte pair %02X %02X is outside GB2312 range; replace unsupported characters",
                         gb.data[i], gb.data[i + 1]);
                byte_vec_free(&gb);
                return -1;
            }
            if (!mode_chinese) {
                byte_vec_push(payload, PAGER_SO_CHINESE);
                mode_chinese = 1;
            }
            byte_vec_push(payload, gb.data[i] & 0x7Fu);
            byte_vec_push(payload, gb.data[i + 1] & 0x7Fu);
            i += 2;
        }
    }

    byte_vec_free(&gb);
    return 0;
}

static uint32_t with_even_parity(uint32_t word)
{
    uint32_t x = word;
    int ones = 0;
    while (x) {
        ones ^= (int)(x & 1u);
        x >>= 1;
    }
    if (ones)
        word |= 1u;
    return word;
}

static uint32_t pocsag_bch(uint32_t word)
{
    uint32_t work = word;
    int i;
    for (i = 0; i < 21; i++) {
        if (work & 0x80000000u)
            work ^= POCSAG_BCH_POLY;
        work <<= 1;
    }
    word |= (work >> 21) & 0x000007FEu;
    return with_even_parity(word);
}

static uint32_t pocsag_address_word(uint32_t capcode, int function_bits)
{
    uint32_t word = 0;
    word |= ((capcode >> 3) & 0x3FFFFu) << 13;
    word |= ((uint32_t)function_bits & 0x3u) << 11;
    return pocsag_bch(word);
}

static int build_message_words(const byte_vec_t *payload, word_vec_t *words)
{
    uint32_t word = 0x80000000u;
    int fill = 0;
    size_t i;

    for (i = 0; i < payload->len; i++) {
        uint8_t c = payload->data[i] & 0x7Fu;
        int bit;
        for (bit = 0; bit < 7; bit++) {
            if (c & (1u << bit))
                word |= 1u << (30 - fill);
            fill++;
            if (fill == 20) {
                word_vec_push(words, pocsag_bch(word));
                word = 0x80000000u;
                fill = 0;
            }
        }
    }

    if (fill > 0)
        word_vec_push(words, pocsag_bch(word));

    return 0;
}

static void append_word_bits(bit_vec_t *bits, uint32_t word)
{
    int i;
    for (i = 31; i >= 0; i--)
        bit_vec_push(bits, (uint8_t)((word >> i) & 1u));
}

static void append_preamble(bit_vec_t *bits, int nbits)
{
    int i;
    for (i = 0; i < nbits; i++)
        bit_vec_push(bits, (uint8_t)((i & 1) ? 0 : 1));
}

static int append_one_call(bit_vec_t *bits, uint32_t address_word, const word_vec_t *message_words, int frame)
{
    size_t next_msg = 0;
    int address_sent = 0;

    do {
        int f;
        append_word_bits(bits, POCSAG_SYNC_WORD);
        for (f = 0; f < 8; f++) {
            int slot;
            for (slot = 0; slot < 2; slot++) {
                if (!address_sent) {
                    if (f == frame && slot == 0) {
                        append_word_bits(bits, address_word);
                        address_sent = 1;
                    } else {
                        append_word_bits(bits, POCSAG_IDLE_WORD);
                    }
                } else if (next_msg < message_words->len) {
                    append_word_bits(bits, message_words->data[next_msg++]);
                } else {
                    append_word_bits(bits, POCSAG_IDLE_WORD);
                }
            }
        }
    } while (!address_sent || next_msg < message_words->len);

    return 0;
}

static int build_pocsag_bits(const byte_vec_t *payload, const options_t *opt, bit_vec_t *bits, word_vec_t *message_words)
{
    uint32_t address_word;
    int frame = (int)(opt->capcode & 7u);
    int r;

    build_message_words(payload, message_words);
    address_word = pocsag_address_word(opt->capcode, opt->function_bits);

    append_preamble(bits, opt->preamble_bits);
    for (r = 0; r < opt->repeats; r++)
        append_one_call(bits, address_word, message_words, frame);

    return 0;
}

static void print_payload_preview(const byte_vec_t *payload)
{
    size_t i;
    printf("Pager payload bytes (%zu):", payload->len);
    for (i = 0; i < payload->len; i++)
        printf(" %02X", payload->data[i]);
    printf("\n");

    printf("Pager payload visible:");
    for (i = 0; i < payload->len; i++) {
        unsigned char c = payload->data[i];
        if (c == PAGER_SI_ASCII)
            printf(" <SI>");
        else if (c == PAGER_SO_CHINESE)
            printf(" <SO>");
        else if (isprint(c))
            printf(" %c", c);
        else
            printf(" <%02X>", c);
    }
    printf("\n");
}

static void print_word_preview(const options_t *opt, const word_vec_t *message_words, const bit_vec_t *bits)
{
    uint32_t addr = pocsag_address_word(opt->capcode, opt->function_bits);
    size_t i;
    size_t show = message_words->len < 16 ? message_words->len : 16;
    double seconds = (double)bits->len / (double)opt->baud;

    printf("Capcode: %u, frame: %u, function: %d\n", opt->capcode, opt->capcode & 7u, opt->function_bits);
    printf("Address codeword: 0x%08" PRIX32 "\n", addr);
    printf("Message codewords (%zu):", message_words->len);
    for (i = 0; i < show; i++)
        printf(" 0x%08" PRIX32, message_words->data[i]);
    if (show < message_words->len)
        printf(" ...");
    printf("\n");
    printf("Total bits: %zu, estimated air time: %.3f s at %d baud\n", bits->len, seconds, opt->baud);
}

#ifndef NO_LIBIIO
static int16_t clip_i16(double v)
{
    long x;
    if (v >= 0.0)
        v += 0.5;
    else
        v -= 0.5;
    x = (long)v;
    if (x > 32767)
        x = 32767;
    if (x < -32768)
        x = -32768;
    return (int16_t)x;
}

static void fsk_sample(const bit_vec_t *bits, const options_t *opt, uint64_t sample_index, double *phase,
                       int16_t *i_out, int16_t *q_out)
{
    uint64_t bit_index = (uint64_t)(((long double)sample_index * (long double)opt->baud) /
                                    (long double)opt->sample_rate);
    int bit;
    double freq;
    double dphi;

    if (bit_index >= (uint64_t)bits->len) {
        *i_out = 0;
        *q_out = 0;
        return;
    }

    bit = bits->data[bit_index] ? 1 : 0;
    if (opt->invert)
        bit ^= 1;

    freq = bit ? opt->deviation_hz : -opt->deviation_hz;
    dphi = 2.0 * M_PI * freq / (double)opt->sample_rate;
    *phase += dphi;
    if (*phase > M_PI)
        *phase -= 2.0 * M_PI;
    else if (*phase < -M_PI)
        *phase += 2.0 * M_PI;

    *i_out = clip_i16(cos(*phase) * (double)opt->amplitude);
    *q_out = clip_i16(sin(*phase) * (double)opt->amplitude);
}

static void sleep_ms(unsigned long ms)
{
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

static struct iio_channel *find_channel_output_first(struct iio_device *dev, const char *name)
{
    struct iio_channel *ch = iio_device_find_channel(dev, name, true);
    if (!ch)
        ch = iio_device_find_channel(dev, name, false);
    return ch;
}

static int write_ch_ll(struct iio_channel *ch, const char *attr, uint64_t value)
{
    long long v = (long long)value;
    if (!ch)
        return -1;
    return iio_channel_attr_write_longlong(ch, attr, v);
}

static int write_ch_double_string(struct iio_channel *ch, const char *attr, double value)
{
    char buf[64];
    if (!ch)
        return -1;
    snprintf(buf, sizeof(buf), "%.2f", value);
    return (int)iio_channel_attr_write(ch, attr, buf);
}

static int write_ch_string(struct iio_channel *ch, const char *attr, const char *value)
{
    if (!ch)
        return -1;
    return (int)iio_channel_attr_write(ch, attr, value);
}

static void disable_dds_tones(struct iio_device *txdev)
{
    unsigned int i;
    unsigned int n = iio_device_get_channels_count(txdev);
    for (i = 0; i < n; i++) {
        struct iio_channel *ch = iio_device_get_channel(txdev, i);
        const char *id = iio_channel_get_id(ch);
        if (id && strstr(id, "altvoltage") == id) {
            iio_channel_attr_write(ch, "raw", "0");
            iio_channel_attr_write(ch, "scale", "0");
        }
    }
}

static int configure_pluto(struct iio_context *ctx, const options_t *opt, struct iio_device **txdev_out,
                           struct iio_channel **tx_i_out, struct iio_channel **tx_q_out)
{
    struct iio_device *phy = iio_context_find_device(ctx, "ad9361-phy");
    struct iio_device *txdev = iio_context_find_device(ctx, "cf-ad9361-dds-core-lpc");
    struct iio_channel *phy_tx0 = NULL;
    struct iio_channel *phy_tx1 = NULL;
    struct iio_channel *lo = NULL;
    struct iio_channel *tx_i = NULL;
    struct iio_channel *tx_q = NULL;

    if (!phy) {
        fprintf(stderr, "IIO device ad9361-phy not found\n");
        return -1;
    }
    if (!txdev) {
        fprintf(stderr, "IIO TX device cf-ad9361-dds-core-lpc not found\n");
        return -1;
    }

    phy_tx0 = find_channel_output_first(phy, "voltage0");
    phy_tx1 = find_channel_output_first(phy, "voltage1");
    lo = iio_device_find_channel(phy, "altvoltage1", true);
    if (!lo)
        lo = iio_device_find_channel(phy, "altvoltage0", true);

    if (write_ch_ll(phy_tx0, "rf_bandwidth", opt->rf_bandwidth) < 0)
        fprintf(stderr, "Warning: failed to set TX rf_bandwidth\n");
    if (write_ch_ll(phy_tx0, "sampling_frequency", opt->sample_rate) < 0)
        fprintf(stderr, "Warning: failed to set TX sampling_frequency\n");
    if (phy_tx1) {
        write_ch_ll(phy_tx1, "rf_bandwidth", opt->rf_bandwidth);
        write_ch_ll(phy_tx1, "sampling_frequency", opt->sample_rate);
    }
    if (write_ch_double_string(phy_tx0, "hardwaregain", opt->gain_db) < 0)
        fprintf(stderr, "Warning: failed to set TX hardwaregain\n");
    if (write_ch_string(phy_tx0, "rf_port_select", "A") < 0)
        fprintf(stderr, "Warning: failed to set TX rf_port_select\n");
    if (lo && write_ch_ll(lo, "frequency", opt->frequency_hz) < 0)
        fprintf(stderr, "Warning: failed to set TX LO frequency\n");
    if (lo && write_ch_string(lo, "powerdown", "0") < 0)
        fprintf(stderr, "Warning: failed to power up TX LO\n");

    disable_dds_tones(txdev);

    tx_i = iio_device_find_channel(txdev, "voltage0", true);
    tx_q = iio_device_find_channel(txdev, "voltage1", true);
    if (!tx_i || !tx_q) {
        fprintf(stderr, "IIO TX voltage0/voltage1 output channels not found\n");
        return -1;
    }

    write_ch_ll(tx_i, "sampling_frequency", opt->sample_rate);
    write_ch_ll(tx_q, "sampling_frequency", opt->sample_rate);

    iio_channel_enable(tx_i);
    iio_channel_enable(tx_q);
    *txdev_out = txdev;
    *tx_i_out = tx_i;
    *tx_q_out = tx_q;
    return 0;
}

static int transmit_pluto(const bit_vec_t *bits, const options_t *opt)
{
    struct iio_context *ctx = NULL;
    struct iio_device *txdev = NULL;
    struct iio_channel *tx_i = NULL;
    struct iio_channel *tx_q = NULL;
    struct iio_buffer *txbuf = NULL;
    uint64_t payload_samples = ((uint64_t)bits->len * opt->sample_rate + (uint64_t)opt->baud - 1u) /
                               (uint64_t)opt->baud;
    uint64_t tail_samples = (opt->sample_rate * (uint64_t)opt->tail_ms) / 1000u;
    uint64_t total_samples = payload_samples + tail_samples;
    size_t tx_buffer_samples = opt->buffer_samples;
    uint64_t sample_index = 0;
    double phase = 0.0;

    if (tx_buffer_samples == 0) {
        if (total_samples > 32000000u) {
            fprintf(stderr, "Auto TX buffer would need %" PRIu64 " samples; use --buffer-samples to choose a smaller chunk size.\n",
                    total_samples);
            return -1;
        }
        tx_buffer_samples = (size_t)total_samples;
        if (tx_buffer_samples < 128)
            tx_buffer_samples = 128;
    }

    printf("Opening IIO context %s\n", opt->uri);
    ctx = iio_create_context_from_uri(opt->uri);
    if (!ctx) {
        fprintf(stderr, "Failed to open IIO context %s\n", opt->uri);
        return -1;
    }

    if (configure_pluto(ctx, opt, &txdev, &tx_i, &tx_q) != 0) {
        iio_context_destroy(ctx);
        return -1;
    }

    txbuf = iio_device_create_buffer(txdev, tx_buffer_samples, false);
    if (!txbuf) {
        fprintf(stderr, "Failed to create TX buffer\n");
        iio_context_destroy(ctx);
        return -1;
    }

    printf("Transmitting %" PRIu64 " samples (%.3f s payload + %.3f s tail), TX buffer %zu samples\n",
           total_samples,
           (double)payload_samples / (double)opt->sample_rate,
           (double)tail_samples / (double)opt->sample_rate,
           tx_buffer_samples);

    while (sample_index < total_samples) {
        char *p_i = (char *)iio_buffer_first(txbuf, tx_i);
        char *p_q = (char *)iio_buffer_first(txbuf, tx_q);
        ptrdiff_t step = iio_buffer_step(txbuf);
        size_t n;
        for (n = 0; n < tx_buffer_samples; n++) {
            int16_t iv = 0;
            int16_t qv = 0;
            if (sample_index < total_samples)
                fsk_sample(bits, opt, sample_index, &phase, &iv, &qv);
            *(int16_t *)p_i = iv;
            *(int16_t *)p_q = qv;
            p_i += step;
            p_q += step;
            if (sample_index < total_samples)
                sample_index++;
        }
        if (iio_buffer_push(txbuf) < 0) {
            fprintf(stderr, "Failed to push TX buffer\n");
            iio_buffer_destroy(txbuf);
            iio_context_destroy(ctx);
            return -1;
        }
    }

    {
        unsigned long hold_ms = (unsigned long)((total_samples * 1000u) / opt->sample_rate);
        if (opt->hold_ms > 0)
            hold_ms = (unsigned long)opt->hold_ms;
        if (hold_ms < 1u)
            hold_ms = 1u;
        printf("Keeping TX context alive for %lu ms\n", hold_ms);
        sleep_ms(hold_ms);
    }

    iio_buffer_destroy(txbuf);
    iio_context_destroy(ctx);
    printf("Done\n");
    return 0;
}

static int transmit_tone_pluto(const options_t *opt)
{
    struct iio_context *ctx = NULL;
    struct iio_device *txdev = NULL;
    struct iio_channel *tx_i = NULL;
    struct iio_channel *tx_q = NULL;
    struct iio_buffer *txbuf = NULL;
    size_t tx_buffer_samples = opt->buffer_samples;
    double phase = 0.0;
    double dphi = 2.0 * M_PI * opt->test_tone_hz / (double)opt->sample_rate;
    unsigned long hold_ms = opt->hold_ms > 0 ? (unsigned long)opt->hold_ms : 10000u;
    size_t n;

    if (tx_buffer_samples == 0) {
        tx_buffer_samples = (size_t)(opt->sample_rate / 10u);
        if (tx_buffer_samples < 128)
            tx_buffer_samples = 128;
    }

    printf("Opening IIO context %s\n", opt->uri);
    ctx = iio_create_context_from_uri(opt->uri);
    if (!ctx) {
        fprintf(stderr, "Failed to open IIO context %s\n", opt->uri);
        return -1;
    }

    if (configure_pluto(ctx, opt, &txdev, &tx_i, &tx_q) != 0) {
        iio_context_destroy(ctx);
        return -1;
    }

    txbuf = iio_device_create_buffer(txdev, tx_buffer_samples, true);
    if (!txbuf) {
        fprintf(stderr, "Failed to create cyclic tone TX buffer\n");
        iio_context_destroy(ctx);
        return -1;
    }

    {
        char *p_i = (char *)iio_buffer_first(txbuf, tx_i);
        char *p_q = (char *)iio_buffer_first(txbuf, tx_q);
        ptrdiff_t step = iio_buffer_step(txbuf);
        for (n = 0; n < tx_buffer_samples; n++) {
            *(int16_t *)p_i = clip_i16(cos(phase) * (double)opt->amplitude);
            *(int16_t *)p_q = clip_i16(sin(phase) * (double)opt->amplitude);
            phase += dphi;
            if (phase > M_PI)
                phase -= 2.0 * M_PI;
            else if (phase < -M_PI)
                phase += 2.0 * M_PI;
            p_i += step;
            p_q += step;
        }
    }

    printf("Transmitting test tone %.1f Hz, TX buffer %zu samples cyclic\n",
           opt->test_tone_hz, tx_buffer_samples);
    if (iio_buffer_push(txbuf) < 0) {
        fprintf(stderr, "Failed to push tone TX buffer\n");
        iio_buffer_destroy(txbuf);
        iio_context_destroy(ctx);
        return -1;
    }

    printf("Holding TX active for %lu ms\n", hold_ms);
    sleep_ms(hold_ms);

    iio_buffer_destroy(txbuf);
    iio_context_destroy(ctx);
    printf("Done\n");
    return 0;
}
#else
static int transmit_pluto(const bit_vec_t *bits, const options_t *opt)
{
    (void)bits;
    (void)opt;
    fprintf(stderr, "This binary was built with -DNO_LIBIIO, so it supports --dry-run only.\n");
    return -1;
}

static int transmit_tone_pluto(const options_t *opt)
{
    (void)opt;
    fprintf(stderr, "This binary was built with -DNO_LIBIIO, so it cannot transmit a test tone.\n");
    return -1;
}
#endif

static int app_main(int argc, char **argv)
{
    options_t opt;
    byte_vec_t payload = {0};
    word_vec_t message_words = {0};
    bit_vec_t bits = {0};
    char err[256] = {0};
    int rc = 0;

    parse_args(argc, argv, &opt);

    if (opt.test_tone) {
        printf("Test tone mode: RF frequency %" PRIu64 " Hz, tone %.1f Hz, sample-rate %" PRIu64 " Hz, gain %.2f dB, amplitude %d\n",
               opt.frequency_hz, opt.test_tone_hz, opt.sample_rate, opt.gain_db, opt.amplitude);
        if (opt.dry_run) {
            free_options(&opt);
            return 0;
        }
        rc = transmit_tone_pluto(&opt) == 0 ? 0 : 1;
        free_options(&opt);
        return rc;
    }

    if (opt.message_file) {
        free(opt.message);
        opt.message = read_file_all(opt.message_file);
        strip_one_trailing_newline(opt.message);
    }
    if (!opt.message) {
        opt.message = read_stdin_all();
        strip_one_trailing_newline(opt.message);
    }
    if (!opt.message || !*opt.message) {
        fprintf(stderr, "Message is empty. Use --message, --msg-file, or stdin.\n");
        free_options(&opt);
        return 2;
    }

    if (build_pager_payload(opt.message, &opt, &payload, err, sizeof(err)) != 0) {
        fprintf(stderr, "Message conversion failed: %s\n", err);
        free_options(&opt);
        return 2;
    }

    build_pocsag_bits(&payload, &opt, &bits, &message_words);
    print_payload_preview(&payload);
    print_word_preview(&opt, &message_words, &bits);

    if (!opt.dry_run) {
        printf("RF frequency: %" PRIu64 " Hz, baud: %d, deviation: %.1f Hz, sample-rate: %" PRIu64 " Hz\n",
               opt.frequency_hz, opt.baud, opt.deviation_hz, opt.sample_rate);
        rc = transmit_pluto(&bits, &opt) == 0 ? 0 : 1;
    }

    byte_vec_free(&payload);
    word_vec_free(&message_words);
    bit_vec_free(&bits);
    free_options(&opt);
    return rc;
}

#ifdef _WIN32
static char *wide_to_utf8(const wchar_t *ws)
{
    int len = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
    char *s;
    if (len <= 0)
        return NULL;
    s = (char *)malloc((size_t)len);
    if (!s)
        return NULL;
    if (WideCharToMultiByte(CP_UTF8, 0, ws, -1, s, len, NULL, NULL) <= 0) {
        free(s);
        return NULL;
    }
    return s;
}

int main(int argc, char **argv)
{
    int wargc = 0;
    int i;
    int rc;
    LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    char **uargv;

    (void)argc;
    (void)argv;

    if (!wargv) {
        fprintf(stderr, "Failed to read Windows command line\n");
        return 2;
    }

    uargv = (char **)calloc((size_t)wargc + 1, sizeof(char *));
    if (!uargv) {
        LocalFree(wargv);
        fprintf(stderr, "Out of memory converting command line\n");
        return 2;
    }

    for (i = 0; i < wargc; i++) {
        uargv[i] = wide_to_utf8(wargv[i]);
        if (!uargv[i]) {
            int j;
            for (j = 0; j < i; j++)
                free(uargv[j]);
            free(uargv);
            LocalFree(wargv);
            fprintf(stderr, "Failed to convert command line to UTF-8\n");
            return 2;
        }
    }

    rc = app_main(wargc, uargv);
    for (i = 0; i < wargc; i++)
        free(uargv[i]);
    free(uargv);
    LocalFree(wargv);
    return rc;
}
#else
int main(int argc, char **argv)
{
    return app_main(argc, argv);
}
#endif
