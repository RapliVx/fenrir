#include "fastboot.h"
#include "debug.h"
#include "string.h"
#include "device_config.h"

#ifdef DEVICE_kj7

static char *append_str(char *dst, const char *src) {
    while (*src) {
        *dst++ = *src++;
    }
    *dst = '\0';
    return dst;
}

static char *append_hex(char *dst, uint64_t val, int min_digits) {
    static const char hex[] = "0123456789abcdef";
    char tmp[16];
    int n = 0;

    do {
        tmp[n++] = hex[val & 0xF];
        val >>= 4;
    } while (val != 0 || n < min_digits);

    *dst++ = '0';
    *dst++ = 'x';
    while (n > 0) {
        *dst++ = tmp[--n];
    }
    *dst = '\0';
    return dst;
}

static const char *skip_spaces(const char *s) {
    if (!s) {
        return "";
    }
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    return s;
}

static bool str_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (*a != *b) {
            return false;
        }
        a++;
        b++;
    }
    return *a == *b;
}

static bool parse_hex64(const char *s, uint64_t *out) {
    uint64_t val = 0;
    int digits = 0;

    s = skip_spaces(s);
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
    }

    while (*s && *s != ' ' && *s != '\t') {
        char c = *s++;
        uint64_t nibble;
        if (c >= '0' && c <= '9') {
            nibble = (uint64_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            nibble = (uint64_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            nibble = (uint64_t)(c - 'A' + 10);
        } else {
            return false;
        }
        if (digits >= 16) {
            return false;
        }
        val = (val << 4) | nibble;
        digits++;
    }

    if (digits == 0 || *skip_spaces(s) != '\0') {
        return false;
    }

    *out = val;
    return true;
}

static bool is_valid_read32_va(uint64_t addr) {
    if ((addr & 3ULL) != 0) {
        return false;
    }
    if (addr >= 0xFFFF000050F00000ULL && addr <= 0xFFFF000062EFFFFCULL) {
        return true;
    }
    if (addr >= 0xFFFF000010000000ULL && addr <= 0xFFFF00001FFFFFFCULL) {
        return true;
    }
    return false;
}

static void emit_log_slice(const uint8_t *buf, uint32_t len, uint32_t max_bytes) {
    char line[57];
    uint32_t pos = 0;

    if (len > max_bytes) {
        pos = len - max_bytes;
        while (pos < len && buf[pos] != '\n') {
            pos++;
        }
        if (pos < len && buf[pos] == '\n') {
            pos++;
        }
    }

    while (pos < len) {
        uint32_t out = 0;
        while (pos < len && out < 56) {
            uint8_t ch = buf[pos++];
            if (ch == '\r') {
                continue;
            }
            if (ch == '\n') {
                break;
            }
            if (ch == '\t') {
                line[out++] = ' ';
            } else if (ch >= 0x20 && ch < 0x7F) {
                line[out++] = (char)ch;
            } else if (ch != '\0') {
                line[out++] = '.';
            }
        }
        if (out > 0) {
            line[out] = '\0';
            fastboot_info(line);
        }
    }
}

static void cmd_status(const char *arg, void *data, unsigned int sz) {
    (void)arg;
    (void)data;
    (void)sz;

    char line[60];
    uint8_t boot_mode = *(const volatile uint8_t *)KJ7_BOOT_MODE_ADDR;
    const char *slot = ((const char *(*)(void))KJ7_GET_SUFFIX_ADDR)();

    fastboot_info("Fenrir + Tachikoma (KJ7 / MT6789)");

    char *p = append_str(line, "g_boot_mode=");
    p = append_hex(p, boot_mode, 2);
    p = append_str(p, " slot=");
    append_str(p, (slot && *slot) ? slot : "unknown");
    fastboot_info(line);

    p = append_str(line, "lk_base=");
    append_hex(p, 0xFFFF000050F00000ULL, 16);
    fastboot_info(line);

    fastboot_okay("");
}

static void cmd_read32(const char *arg, void *data, unsigned int sz) {
    (void)data;
    (void)sz;

    uint64_t addr = 0;
    if (!parse_hex64(arg, &addr)) {
        fastboot_fail("usage: oem read32 <hex_va>");
        return;
    }
    if (!is_valid_read32_va(addr)) {
        fastboot_fail("unaligned or out-of-range va");
        return;
    }

    uint32_t val = READ32NC(addr);
    char line[60];
    char *p = append_hex(line, addr, 16);
    p = append_str(p, ": ");
    append_hex(p, val, 8);
    fastboot_info(line);
    fastboot_okay("");
}

static void cmd_lklog(const char *arg, void *data, unsigned int sz) {
    (void)data;
    (void)sz;

    const char *opt = skip_spaces(arg);
    uint32_t max_bytes = str_eq(opt, "all") ? 16384U : 2048U;

    const volatile uint32_t *sram_hdr =
            *(const volatile uint32_t * const volatile *)KJ7_LOG_SRAM_HDR_PTR_ADDR;
    const uint8_t *dram_buf =
            *(const uint8_t * const volatile *)KJ7_LOG_DRAM_BUF_PTR_ADDR;

    if (sram_hdr && dram_buf && (sram_hdr[0x10 / 4] & 0x200U)) {
        uint32_t buf_size = sram_hdr[0x18 / 4];
        uint32_t lk_off = sram_hdr[0x48 / 4];
        uint32_t lk_len = sram_hdr[0x4C / 4];
        if (buf_size > 0 && lk_off < buf_size) {
            uint32_t avail = buf_size - lk_off;
            if (lk_len > avail) {
                lk_len = avail;
            }
            emit_log_slice(dram_buf + lk_off, lk_len, max_bytes);
            fastboot_okay("");
            return;
        }
    }

    uint32_t early_len = *(const volatile uint32_t *)KJ7_LOG_EARLY_LEN_ADDR;
    if (early_len > 0x5000U) {
        early_len = 0x5000U;
    }
    emit_log_slice((const uint8_t *)KJ7_LOG_EARLY_BUF_ADDR, early_len, max_bytes);
    fastboot_okay("");
}

static void reboot_with_rtc_flag(uint32_t rtc_flag) {
    fastboot_okay("");
    udelay(50000);
    ((void (*)(uint32_t))KJ7_RTC_MARK_ADDR)(rtc_flag);
    ((void (*)(uint32_t, uint32_t))KJ7_ARCH_RESET_ADDR)(1, 7);
}

static void cmd_reboot_recovery(const char *arg, void *data, unsigned int sz) {
    (void)arg;
    (void)data;
    (void)sz;
    reboot_with_rtc_flag(2);
}

static void cmd_reboot_fastboot(const char *arg, void *data, unsigned int sz) {
    (void)arg;
    (void)data;
    (void)sz;
    reboot_with_rtc_flag(3);
}

__attribute__((section(".text.main"))) void main(void) {
    printf("Entered pre-notify_enter_fastboot() KJ7 stage2 payload!\n");

    fastboot_publish("fenrir", "Fenrir + Tachikoma KJ7");
    fastboot_publish("fenrir-payload", "stage1+2+3");

    fastboot_register("oem status", cmd_status, true, false);
    fastboot_register("oem read32", cmd_read32, true, false);
    fastboot_register("oem lklog", cmd_lklog, true, false);
    fastboot_register("oem reboot-recovery", cmd_reboot_recovery, true, false);
    fastboot_register("oem reboot-fastboot", cmd_reboot_fastboot, true, false);

    notify_enter_fastboot();
}

#else

void cmd_r0rt1z2(const char *arg, void *data, unsigned int sz) {
    video_printf("r0rt1z2 was here...\n");
    fastboot_info("pwned by r0rt1z2");
    fastboot_okay("");
}

__attribute__((section(".text.main"))) void main(void) {
    // This payload executes right before LK notifies the system to enter
    // fastboot mode. This is the perfect spot to register custom fastboot
    // commands that will be available during the fastboot session.
    printf("Entered pre-notify_enter_fastboot() stage2 payload!\n");
    fastboot_register("oem r0rt1z2", cmd_r0rt1z2, true, false);
    notify_enter_fastboot();
}

#endif
