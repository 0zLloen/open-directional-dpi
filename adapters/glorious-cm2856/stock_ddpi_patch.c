/*
 * Glorious Forge Series One Pro (CM2856_Mouse_USB_v1.00.00) — Surgical OpenDDPIv1 Extension
 *
 * Linked at 0x0001CD00 (immediately following the 93,328-byte stock application image
 * 0x00006000..0x0001CC8F). Preserves 100% of stock USB, 2.4 GHz wireless, sensor,
 * button/wheel, LED, and Compx bootloader re-entry functionality.
 *
 * SPDX-License-Identifier: MIT
 */

#include "../../core/directional_dpi.h"

/* Minimal freestanding memcpy / memset for -nostdlib builds */
void *memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

void *memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) {
        d[i] = (uint8_t)c;
    }
    return dst;
}

/* Fixed hardware & stock firmware addresses (verified from CM2856 disassembly) */
#define NRF_P1_IN_REG                (*(volatile uint32_t *)0x50000810u)
#define BOOT_CHORD_MASK_P1           ((1u << 15) | (1u << 13) | (1u << 0)) /* LMB + RMB + DPI */

#define COMPX_BL_MAGIC_SRAM_ADDR     (*(volatile uint32_t *)0x2003FFFCu)
#define COMPX_BL_MAGIC_VALUE         0xA55AA55Au

#define STOCK_SENSOR_STATE_MOTION    (*(volatile uint8_t  *)0x20003020u)
#define STOCK_SENSOR_STATE_DX        (*(volatile int16_t  *)0x2000302Eu)
#define STOCK_SENSOR_STATE_DY        (*(volatile int16_t  *)0x20003030u)

#define STOCK_USB_FEAT_FLAG          (*(volatile uint8_t  *)0x200032D4u)
#define STOCK_USB_GETFEAT_PTR        (*(uint8_t * volatile *)0x200032D8u)
#define STOCK_USB_FEAT_BUF           ((uint8_t *)0x20004F28u)

#define DDPI_FLASH_STORAGE_ADDR      0x0007E000u
#define DDPI_SRAM_STATE_ADDR         0x2003F000u
#define DDPI_SRAM_INIT_MAGIC         0x44445049u /* "DDPI" */

/* Stock firmware function pointers (Thumb bit +1 set) */
typedef void    (*stock_void_fn_t)(void);
typedef uint8_t (*stock_flash_erase_fn_t)(uint32_t flash_addr);
typedef uint8_t (*stock_flash_write_fn_t)(uint32_t flash_addr, const void *src, uint32_t len);

#define STOCK_FN_NVIC_RESET          ((stock_void_fn_t)0x000071B9u)
#define STOCK_FN_LOAD_FLASH_CFG      ((stock_void_fn_t)0x0000D4A1u)
#define STOCK_FN_USB_PROTOCOL        ((stock_void_fn_t)0x000151ADu)
#define STOCK_FN_PAW3370_BURST       ((stock_void_fn_t)0x0001708Du)
#define STOCK_FN_FLASH_ERASE_PAGE    ((stock_flash_erase_fn_t)0x0000BE79u)
#define STOCK_FN_FLASH_WRITE         ((stock_flash_write_fn_t)0x0000BED9u)

typedef struct {
    uint32_t      init_magic;
    ddpi_engine_t engine;
    uint32_t      burst_calls; /* Clock for the idle reset (ddpi_paw3370_burst_wrapper) */
    uint16_t      sensor_dpi;  /* DPI last written to the sensor (hook 4); outside the engine, so ddpi_engine_init keeps it */
} ddpi_sram_state_t;

/* Engine state must never reach the Compx bootloader magic word at 0x2003FFFC */
_Static_assert(DDPI_SRAM_STATE_ADDR + sizeof(ddpi_sram_state_t) <= 0x2003FFFCu,
               "ddpi_sram_state_t overlaps COMPX_BL_MAGIC_SRAM_ADDR");

static inline ddpi_sram_state_t *get_ddpi_state(void) {
    return (ddpi_sram_state_t *)DDPI_SRAM_STATE_ADDR;
}

static void ddpi_enter_compx_bootloader(void) {
    COMPX_BL_MAGIC_SRAM_ADDR = COMPX_BL_MAGIC_VALUE;
    __asm__ volatile("dsb sy\n\tisb sy" ::: "memory");
    STOCK_FN_NVIC_RESET();
}

static bool ddpi_save_flash_page_0x7E000(const ddpi_profile_v1_t *profile) {
    uint8_t aligned_buf[32] __attribute__((aligned(4)));
    memset(aligned_buf, 0xFF, sizeof(aligned_buf));
    ddpi_profile_serialize(profile, aligned_buf);

    /* Every save is a page erase (nRF52840: ~10,000 cycles per page), so an unchanged
     * profile is not written again. */
    const uint8_t *stored = (const uint8_t *)DDPI_FLASH_STORAGE_ADDR;
    size_t i = 0u;
    while (i < DDPI_PROFILE_SERIALIZED_LEN && stored[i] == aligned_buf[i]) {
        ++i;
    }
    if (i == DDPI_PROFILE_SERIALIZED_LEN) {
        return true;
    }

    uint8_t erase_rc = STOCK_FN_FLASH_ERASE_PAGE(DDPI_FLASH_STORAGE_ADDR);
    if (erase_rc != 0u) {
        return false;
    }
    uint8_t write_rc = STOCK_FN_FLASH_WRITE(DDPI_FLASH_STORAGE_ADDR, aligned_buf, sizeof(aligned_buf));
    return (write_rc == 0u);
}

static void ddpi_ensure_initialized(void) {
    ddpi_sram_state_t *st = get_ddpi_state();
    if (st->init_magic == DDPI_SRAM_INIT_MAGIC) {
        return;
    }
    ddpi_engine_init(&st->engine, 800u);

    /* Attempt to load saved profile from dedicated flash page 0x0007E000 */
    const uint8_t *flash_ptr = (const uint8_t *)DDPI_FLASH_STORAGE_ADDR;
    ddpi_profile_v1_t stored;
    if (ddpi_profile_deserialize(flash_ptr, &stored)) {
        ddpi_engine_set_profile(&st->engine, &stored);
    }
    st->init_magic = DDPI_SRAM_INIT_MAGIC;
}

#ifdef DDPI_DEBUG_PEEK
/*
 * Debug builds only (-DDDPI_DEBUG_PEEK, build_and_verify_patch.py --debug-peek): opcode 0x7E reads
 * memory, for reverse engineering what the bootloader's VerifyByAddress refuses (0x0..0x5FFF and
 * 0x4D800 up). Not part of the protocol spec and never in a release build: it would let any host
 * program read the unit's pairing ID.
 *   request payload:  [0..3] "PEEK", [4..7] address (u32 LE), [8] length 1..48
 *   response payload: [0..3] address, [4] length, [5..] data; status 0xA4 outside the ranges below
 * Ranges: flash, FICR + UICR, RAM (bytes); NVMC + ACL registers (aligned 32-bit reads only).
 * Returns false (the core then answers 0xA3) unless the CRC and "PEEK" match.
 */
#define DDPI_DEBUG_OPCODE_PEEK 0x7Eu
static bool ddpi_debug_peek(const uint8_t *req, uint8_t *resp) {
    static const uint8_t magic[4] = {0x50u, 0x45u, 0x45u, 0x4Bu}; /* "PEEK" */
    uint16_t crc = (uint16_t)(req[62] | ((uint16_t)req[63] << 8));
    if (crc != ddpi_crc16_ccitt(req, 62u) || req[8] != magic[0] || req[9] != magic[1] ||
        req[10] != magic[2] || req[11] != magic[3]) {
        return false;
    }
    uint32_t addr = (uint32_t)req[12] | ((uint32_t)req[13] << 8) | ((uint32_t)req[14] << 16) | ((uint32_t)req[15] << 24);
    uint32_t len = req[16];
    uint32_t end = addr + len;
    bool bytes_ok = (end <= 0x00100000u) || (addr >= 0x10000000u && end <= 0x10002000u) ||
                    (addr >= 0x20000000u && end <= 0x20040000u);
    bool words_ok = addr >= 0x4001E000u && end <= 0x4001F000u && ((addr | len) & 3u) == 0u;
    bool ok = len >= 1u && len <= 48u && end > addr && (bytes_ok || words_ok);

    memset(resp, 0, DDPI_HID_PACKET_LEN);
    resp[0] = 0x44u; resp[1] = 0x50u; resp[2] = DDPI_PROFILE_VERSION;
    resp[3] = ok ? 0xA1u : 0xA4u;
    resp[4] = req[4]; resp[5] = DDPI_HID_NAMESPACE; resp[6] = req[6]; resp[7] = req[7];
    if (ok) {
        memcpy(&resp[8], &req[12], 5u);
        if (words_ok) {
            for (uint32_t i = 0u; i < len; i += 4u) {
                uint32_t w = *(volatile uint32_t *)(addr + i);
                memcpy(&resp[13u + i], &w, 4u);
            }
        } else {
            memcpy(&resp[13], (const void *)addr, len);
        }
    }
    crc = ddpi_crc16_ccitt(resp, 62u);
    resp[62] = (uint8_t)crc; resp[63] = (uint8_t)(crc >> 8);
    return true;
}
#endif

/*
 * Stock USB Feature report epilogue helper: jumps into 0x000151F8 with
 * r4 = 0x20004F28 and r5 = 0x200032D4 so both Wired USB (memcpy to *0x200032D8)
 * and Wireless 2.4 GHz response flags are updated identically to stock.
 */
__attribute__((naked)) static void stock_usb_finish_response(void) {
    __asm__ volatile(
        "push {r4, r5, r6, lr}\n\t"
        "ldr  r4, =0x20004F28\n\t"
        "ldr  r5, =0x200032D4\n\t"
        "ldr  r3, =0x000151F9\n\t"
        "bx   r3\n\t"
    );
}

/*
 * Hook 1: Called from 0x0000E874 in main() right after GPIO init (0x0C5B8).
 *   1. Checks hardware boot recovery chord (LMB + RMB + DPI held low on P1).
 *   2. Calls stock flash config loader (0x0D4A0).
 *   3. Initializes Open Directional DPI v1 engine and loads profile from 0x0007E000.
 */
__attribute__((used, section(".text.entry_boot_init")))
void ddpi_boot_init_wrapper(void) {
    if ((NRF_P1_IN_REG & BOOT_CHORD_MASK_P1) == 0u) {
        ddpi_enter_compx_bootloader();
    }
    STOCK_FN_LOAD_FLASH_CFG();
    ddpi_sram_state_t *st = get_ddpi_state();
    st->init_magic = 0u;
    ddpi_ensure_initialized();
}

/*
 * Hook 2: Called from 0x0000E8CE in main() instead of 0x151AC (usb_protocol_process).
 */
__attribute__((used, section(".text.entry_usb_proto")))
void ddpi_usb_protocol_wrapper(void) {
    if (STOCK_USB_FEAT_FLAG == 0u) {
        return;
    }

    uint8_t *feat = STOCK_USB_FEAT_BUF;

    /* Check for Open Directional DPI v1 packet (namespace 0xDF at feat[5], 'P' at feat[1]) */
    if (feat[1] == 0x50u && feat[5] == DDPI_HID_NAMESPACE) {
        ddpi_ensure_initialized();
        ddpi_sram_state_t *st = get_ddpi_state();
        ddpi_engine_set_sensor_dpi(&st->engine, st->sensor_dpi);
        ddpi_engine_set_clock_ms(&st->engine, st->burst_calls); /* lets a host measure the idle-reset clock */

        uint8_t req_copy[DDPI_HID_PACKET_LEN];
        memcpy(req_copy, feat, DDPI_HID_PACKET_LEN);
        req_copy[0] = 0x44u; /* Restore 'D': the USB ISR and the 2.4 GHz receiver set feat[0] = 0xA0 */
        if (req_copy[2] == 0x02u) {
            /* Relayed through the 258a:2031 receiver: it only forwards packets with feat[2] = 0x02
             * (target: mouse) and forwards feat[3] + 6 bytes, so hosts send feat[3] = 0x3A. Both are
             * transport bytes; the CRC covers the canonical packet (feat[2] = 1, feat[3] = 0). */
            req_copy[2] = DDPI_PROFILE_VERSION;
            req_copy[3] = 0u;
        }
#ifdef DDPI_DEBUG_PEEK
        if (req_copy[6] == DDPI_DEBUG_OPCODE_PEEK && ddpi_debug_peek(req_copy, feat)) {
            stock_usb_finish_response();
            return;
        }
#endif
        ddpi_hid_handle_feature_report(
            &st->engine,
            req_copy,
            feat,
            ddpi_save_flash_page_0x7E000,
            ddpi_enter_compx_bootloader
        );
        stock_usb_finish_response();
        return;
    }

    /* Check if this is the standard Glorious Firmware Version query (0x00, 0x81) */
    bool is_ver_query = (feat[4] == 0x00u && feat[5] == 0x81u);

    /* Execute 100% unmodified stock USB protocol handler */
    STOCK_FN_USB_PROTOCOL();

    /* Stamp "DP01" into unused bytes of the FW version response: [16..19] (cable) and [12..15],
     * because over 2.4 GHz only the first 16 bytes of that reply travel (feat[3] = 3 -> 9 -> 2 chunks) */
    if (is_ver_query && feat[0] == 0xA1u) {
        static const uint8_t stamp[4] = {0x44u, 0x50u, 0x30u, 0x31u}; /* "DP01" */
        uint8_t *usb_get_buf = STOCK_USB_GETFEAT_PTR;
        memcpy(&feat[12], stamp, 4);
        memcpy(&feat[16], stamp, 4);
        if (usb_get_buf != NULL) {
            memcpy(&usb_get_buf[12], stamp, 4);
            memcpy(&usb_get_buf[16], stamp, 4);
        }
    }
}

/*
 * Hook 3: Called from 0x000131D8 & 0x00013278 instead of 0x1708C (paw3370_read_motion_burst).
 */
__attribute__((used, section(".text.entry_sensor_burst")))
void ddpi_paw3370_burst_wrapper(void) {
    STOCK_FN_PAW3370_BURST();

    /* The idle reset counts these calls as milliseconds. Stock has no usable free-running ms clock,
     * but it calls the burst once per 1 ms TIMER1 tick at 0x13278, motion or not, plus once
     * per tick at 0x131D8 while the sensor's motion pin is low. So a gap without motion
     * counts 1 call per ms. A stalled main loop merges ticks, which only delays the reset.
     * Measured on the cable (21ea252, 2026-11-13): 1000.0 calls/s with the mouse still.
     * Measured over 2.4 GHz (21ea252 via 258a:2031, 2026-11-17): 6,793 calls in 6.794 s (999.9/s;
     * 1000/s on consecutive 1 s intervals) with the mouse still; TIMER1 runs in every awake radio
     * state and stops only on the way into System OFF (stock disassembly and emulation). */
    ddpi_sram_state_t *st = get_ddpi_state();
    st->burst_calls++;

    if ((STOCK_SENSOR_STATE_MOTION & 0x80u) != 0u) {
        ddpi_ensure_initialized();

        int16_t raw_dx = STOCK_SENSOR_STATE_DX;
        int16_t raw_dy = STOCK_SENSOR_STATE_DY;
        int16_t out_dx = raw_dx;
        int16_t out_dy = raw_dy;

        ddpi_engine_set_sensor_dpi(&st->engine, st->sensor_dpi); /* single-DPI-stage profiles */
        ddpi_process_motion(&st->engine, raw_dx, raw_dy, st->burst_calls, &out_dx, &out_dy);

        STOCK_SENSOR_STATE_DX = out_dx;
        STOCK_SENSOR_STATE_DY = out_dy;
    }
}

/* Hook 4: bl at 0x00017864 in the stock sensor DPI writer 0x17860 (after push {r4, lr}; mov r4, r0).
 * Every DPI path calls it (DPI button, DPI shift press 0xA74A / release 0xA752, DPI-adjust wheel,
 * host DPI commands, profile switch, sensor init and re-init 0x19584); no RAM variable holds the DPI
 * while DPI shift is held. r0 = DPI X; r1..r3, r12 are dead here and the next subs sets the flags.
 * Only a u16 store: the main-loop wrappers hand it to the engine.
 * ponytail: requested DPI, not effective; stock DPI 0 (wheel adjust) runs the sensor at 12800 but
 * reads as 0 = unknown. Store ((((dpi / step) - 1) & 0xFF) + 1) * step if that ever matters. */
__attribute__((used, section(".text.entry_cpi_note")))
uint32_t ddpi_cpi_write_note(uint32_t dpi) {
    get_ddpi_state()->sensor_dpi = (uint16_t)dpi;
    return dpi - 0x2700u; /* the replaced instruction: sub.w r0, r0, #0x2700 */
}

/*
 * Stock 2.4 GHz reply transmitter (0x15D74) sends feat[3] + 6 bytes, re-read per chunk. An
 * open-directional-dpi reply keeps its status (0xA1..0xA4) in feat[3], which would stream ~170
 * bytes and overrun the receiver's 64-byte reply buffer. Both length reads (0x15D8C, 0x15DB4)
 * call this instead: r1 = min(feat[3] + 6, 64), r6 = feat buffer. Only r1 and the flags change
 * (the next instruction is a cmp); stock replies are never longer than 64 bytes.
 */
__attribute__((naked, used, section(".text.entry_rf_len_clamp")))
void ddpi_rf_reply_len_clamp(void) {
    __asm__ volatile(
        "ldrb r1, [r6, #3]\n\t"
        "adds r1, r1, #6\n\t"
        "cmp  r1, #64\n\t"
        "it   hi\n\t"
        "movhi r1, #64\n\t"
        "bx   lr\n\t"
    );
}
