#include <mime/ddk.h>
#include "rtl.h"

#define SCREEN_WIDTH 640
#define SCREEN_HEIGHT 480
#define ROW_BYTES 80
#define CHAR_WIDTH 8
#define CHAR_HEIGHT 13
#define LINE_HEIGHT 14
#define VGA_MEMORY 0xA0000
#define VGA_MEMORY_SIZE 0x20000
#define VGA_REGISTERS_SIZE 0x400

/* the registers of the adapter, as offsets in port space. */
#define SEQ_ADDRESS 0x3C4
#define SEQ_DATA 0x3C5
#define DAC_INDEX 0x3C8
#define DAC_DATA 0x3C9
#define GRAPH_ADDRESS 0x3CE
#define GRAPH_DATA 0x3CF

/* a word for an index register: the index low, its value high. */
#define SEQ_ALL_PLANES 0x0F02
#define GRAPH_ALL_BITS 0xFF08
#define GRAPH_COLOR_DONT_CARE 0x0007
#define GRAPH_MODE 5

/* the hal routines the library asks, by their place in the private dispatch table of windows 26300. */
#define HAL_FIND_BUS_ADDRESS_TRANSLATION 9
#define HAL_RESET_DISPLAY 10
#define HAL_QUERY_IO_PORT_ACCESS_SUPPORTED 44

NTKERNELAPI PVOID NTAPI MmMapIoSpaceEx(PHYSICAL_ADDRESS address, SIZE_T size, ULONG protect);
NTKERNELAPI void NTAPI MmUnmapIoSpace(PVOID address, SIZE_T size);

typedef struct HAL_PRIVATE_DISPATCH {
    ULONG Version;
    PVOID Routines[162];
} HAL_PRIVATE_DISPATCH;
NTKERNELAPI extern HAL_PRIVATE_DISPATCH HalPrivateDispatchTable;

typedef BOOLEAN(NTAPI *HAL_FIND_TRANSLATION)(PHYSICAL_ADDRESS address, PULONG space, PPHYSICAL_ADDRESS translated,
                                             PULONG_PTR context, BOOLEAN next_bus);
typedef BOOLEAN(NTAPI *HAL_BOOLEAN)(void);

typedef struct BITMAP_HEADER {
    ULONG Size;
    LONG Width;
    LONG Height;
    USHORT Planes;
    USHORT BitCount;
    ULONG Compression;
    ULONG SizeImage;
    LONG XPelsPerMeter;
    LONG YPelsPerMeter;
    ULONG ClrUsed;
    ULONG ClrImportant;
} BITMAP_HEADER;

#define BITMAP_RLE4 2
#define BITMAP_BITS 104

/*
 * register programs, a zero ends one. 0x10 is one port access: bit 3 reads, bit 2 takes words, bit 1 an array with
 * its count. 0x20 writes an indexed set as words, 0x21 the same as index and value bytes, 0x22 masks a register.
 */
#define OUT_BYTE 0x10
#define OUT_WORD 0x14
#define OUT_WORDS 0x16
#define IN_BYTE 0x18
#define INDEXED_WORDS 0x20
#define INDEXED_BYTES 0x21
#define MASKED_BYTE 0x22
#define END_PROGRAM 0

/* the attribute controller after another owner of the adapter: the identity palette, video on. */
static const USHORT g_attributes_program[] = {
    IN_BYTE, 0x3DA,
    INDEXED_BYTES, 0x3C0, 16, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
    IN_BYTE, 0x3DA,
    OUT_BYTE, 0x3C0, 0x20,
    END_PROGRAM,
};

/* mode 12h, 640 by 480 in 16 colors over four planes. */
static const USHORT g_mode_program[] = {
    OUT_WORDS, 0x3C4, 5, 0x0100, 0x0101, 0x0F02, 0x0003, 0x0604,
    OUT_BYTE, 0x3C2, 0xE3,
    OUT_WORD, 0x3CE, 0x0506,
    OUT_BYTE, 0x3C4, 0x00,
    OUT_BYTE, 0x3C5, 0x03,
    OUT_WORD, 0x3D4, 0x0511,
    INDEXED_WORDS, 0x3D4, 25, 0,
    0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0x0B, 0x3E, 0x00, 0x40, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0xEA, 0x8C, 0xDF, 0x28, 0x00, 0xE7, 0x04, 0xE3, 0xFF,
    IN_BYTE, 0x3DA,
    INDEXED_BYTES, 0x3C0, 21, 0,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 0x01, 0x00, 0x0F, 0x00, 0x00,
    INDEXED_WORDS, 0x3CE, 9, 0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0F, 0xFF,
    OUT_BYTE, 0x3C6, 0xFF,
    IN_BYTE, 0x3DA,
    OUT_BYTE, 0x3C0, 0x20,
    END_PROGRAM,
};

/* the sixteen colors a reset leaves: a ramp from black to white with a blue cast, in the six bits of the dac. */
static const UCHAR g_reset_palette[16][3] = {
    {0x00, 0x00, 0x00}, {0x04, 0x1C, 0x2A}, {0x08, 0x1F, 0x2B}, {0x0D, 0x21, 0x2D},
    {0x11, 0x24, 0x2E}, {0x15, 0x26, 0x30}, {0x19, 0x29, 0x31}, {0x1D, 0x2B, 0x33},
    {0x22, 0x2E, 0x34}, {0x26, 0x30, 0x36}, {0x2A, 0x33, 0x37}, {0x2E, 0x35, 0x39},
    {0x32, 0x38, 0x3A}, {0x37, 0x3A, 0x3C}, {0x3B, 0x3D, 0x3D}, {0x3F, 0x3F, 0x3F},
};

static const UCHAR g_left_mask[8] = {0xFF, 0x7F, 0x3F, 0x1F, 0x0F, 0x07, 0x03, 0x01};
static const UCHAR g_right_mask[8] = {0x80, 0xC0, 0xE0, 0xF0, 0xF8, 0xFC, 0xFE, 0xFF};
static const UCHAR g_pixel_mask[8] = {0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01};

/* four pixels of a plane, leftmost in bit 3, spread to the low bit of four packed pixels in memory order. */
static const ULONG g_spread[16] = {0x0000, 0x0100, 0x1000, 0x1100, 0x0001, 0x0101, 0x1001, 0x1101,
                                   0x0010, 0x0110, 0x1010, 0x1110, 0x0011, 0x0111, 0x1011, 0x1111};

/*
 * the letters, mime's own: a 5 by 7 matrix for the characters from space to tilde, a byte per column with the top
 * row in bit 0, set in the 8 by 13 cell of the library. any other character is an empty cell.
 */
#define GLYPH_FIRST 0x20
#define GLYPH_TOP 3
#define GLYPH_ROWS 7
static const UCHAR g_glyphs[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x00, 0x07, 0x00, 0x07, 0x00},
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, {0x24, 0x2A, 0x7F, 0x2A, 0x12}, {0x23, 0x13, 0x08, 0x64, 0x62},
    {0x36, 0x49, 0x55, 0x22, 0x50}, {0x00, 0x05, 0x03, 0x00, 0x00}, {0x00, 0x1C, 0x22, 0x41, 0x00},
    {0x00, 0x41, 0x22, 0x1C, 0x00}, {0x14, 0x08, 0x3E, 0x08, 0x14}, {0x08, 0x08, 0x3E, 0x08, 0x08},
    {0x00, 0x50, 0x30, 0x00, 0x00}, {0x08, 0x08, 0x08, 0x08, 0x08}, {0x00, 0x60, 0x60, 0x00, 0x00},
    {0x20, 0x10, 0x08, 0x04, 0x02}, {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x00, 0x56, 0x36, 0x00, 0x00}, {0x08, 0x14, 0x22, 0x41, 0x00}, {0x14, 0x14, 0x14, 0x14, 0x14},
    {0x00, 0x41, 0x22, 0x14, 0x08}, {0x02, 0x01, 0x51, 0x09, 0x06}, {0x32, 0x49, 0x79, 0x41, 0x3E},
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36}, {0x3E, 0x41, 0x41, 0x41, 0x22},
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41}, {0x7F, 0x09, 0x09, 0x09, 0x01},
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F}, {0x00, 0x41, 0x7F, 0x41, 0x00},
    {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41}, {0x7F, 0x40, 0x40, 0x40, 0x40},
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F}, {0x3E, 0x41, 0x41, 0x41, 0x3E},
    {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E}, {0x7F, 0x09, 0x19, 0x29, 0x46},
    {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01}, {0x3F, 0x40, 0x40, 0x40, 0x3F},
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F}, {0x63, 0x14, 0x08, 0x14, 0x63},
    {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43}, {0x00, 0x7F, 0x41, 0x41, 0x00},
    {0x02, 0x04, 0x08, 0x10, 0x20}, {0x00, 0x41, 0x41, 0x7F, 0x00}, {0x04, 0x02, 0x01, 0x02, 0x04},
    {0x40, 0x40, 0x40, 0x40, 0x40}, {0x00, 0x01, 0x02, 0x04, 0x00}, {0x20, 0x54, 0x54, 0x54, 0x78},
    {0x7F, 0x48, 0x44, 0x44, 0x38}, {0x38, 0x44, 0x44, 0x44, 0x20}, {0x38, 0x44, 0x44, 0x48, 0x7F},
    {0x38, 0x54, 0x54, 0x54, 0x18}, {0x08, 0x7E, 0x09, 0x01, 0x02}, {0x0C, 0x52, 0x52, 0x52, 0x3E},
    {0x7F, 0x08, 0x04, 0x04, 0x78}, {0x00, 0x44, 0x7D, 0x40, 0x00}, {0x20, 0x40, 0x44, 0x3D, 0x00},
    {0x7F, 0x10, 0x28, 0x44, 0x00}, {0x00, 0x41, 0x7F, 0x40, 0x00}, {0x7C, 0x04, 0x18, 0x04, 0x78},
    {0x7C, 0x08, 0x04, 0x04, 0x78}, {0x38, 0x44, 0x44, 0x44, 0x38}, {0x7C, 0x14, 0x14, 0x14, 0x08},
    {0x08, 0x14, 0x14, 0x18, 0x7C}, {0x7C, 0x08, 0x04, 0x04, 0x08}, {0x48, 0x54, 0x54, 0x54, 0x20},
    {0x04, 0x3F, 0x44, 0x40, 0x20}, {0x3C, 0x40, 0x40, 0x20, 0x7C}, {0x1C, 0x20, 0x40, 0x20, 0x1C},
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, {0x44, 0x28, 0x10, 0x28, 0x44}, {0x0C, 0x50, 0x50, 0x50, 0x3C},
    {0x44, 0x64, 0x54, 0x4C, 0x44}, {0x00, 0x08, 0x36, 0x41, 0x00}, {0x00, 0x00, 0x7F, 0x00, 0x00},
    {0x00, 0x41, 0x36, 0x08, 0x00}, {0x02, 0x01, 0x02, 0x04, 0x02},
};

/* where the registers and the memory of the adapter are. a zero register base is port space as it is. */
static PVOID g_register_base;
static volatile UCHAR *g_memory;
static ULONG g_x, g_y;
static ULONG g_text_color = 15;
static ULONG g_scroll_left, g_scroll_top, g_scroll_right = SCREEN_WIDTH - 1, g_scroll_bottom = SCREEN_HEIGHT - 1;
static BOOLEAN g_restore_row;

static USHORT port_of(USHORT offset)
{
    return (USHORT)((USHORT)(ULONG_PTR)g_register_base + offset);
}

static UCHAR in_byte(USHORT offset)
{
    UCHAR value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port_of(offset)));
    return value;
}

static void in_word(USHORT offset)
{
    USHORT value;
    __asm__ volatile("inw %1, %0" : "=a"(value) : "Nd"(port_of(offset)));
    (void)value;
}

static void out_byte(USHORT offset, UCHAR value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port_of(offset)));
}

static void out_word(USHORT offset, USHORT value)
{
    __asm__ volatile("outw %0, %1" : : "a"(value), "Nd"(port_of(offset)));
}

/* the write and read mode of the graphics controller, the rest of its mode register kept. */
static void set_mode(UCHAR mode)
{
    out_byte(GRAPH_ADDRESS, GRAPH_MODE);
    out_byte(GRAPH_DATA, (in_byte(GRAPH_DATA) & 0xF4) | mode);
}

static BOOLEAN hal_boolean(ULONG routine)
{
    HAL_BOOLEAN ask = (HAL_BOOLEAN)HalPrivateDispatchTable.Routines[routine];
    return ask && ask();
}

/* VgaInterpretCmdStream of BOOTVID 26300. */
static BOOLEAN run_program(const USHORT *at)
{
    for (USHORT command = *at; command != END_PROGRAM; command = *at) {
        USHORT port = at[1];
        switch (command & 0xF0) {
        case 0x10:
            if (command & 8) {
                if (command & 4)
                    in_word(port);
                else
                    in_byte(port);
                at += 2;
            } else if (command & 2) {
                USHORT count = at[2];
                at += 3;
                for (; count; count--, at++) {
                    if (command & 4)
                        out_word(port, *at);
                    else
                        out_byte(port, (UCHAR)*at);
                }
            } else {
                if (command & 4)
                    out_word(port, at[2]);
                else
                    out_byte(port, (UCHAR)at[2]);
                at += 3;
            }
            break;
        case 0x20: {
            USHORT count = at[2], index = at[3];
            if (command == INDEXED_WORDS) {
                for (at += 4; count; count--, at++, index++)
                    out_word(port, (USHORT)(index + (*at << 8)));
            } else if (command == INDEXED_BYTES) {
                for (at += 4; count; count--, at++, index++) {
                    out_byte(port, (UCHAR)index);
                    out_byte(port, (UCHAR)*at);
                }
            } else if (command == MASKED_BYTE) {
                out_byte(port, (UCHAR)((in_byte(port) & count) ^ index));
                at += 4;
            } else {
                return FALSE;
            }
            break;
        }
        case 0xF0:
            at++;
            break;
        default:
            return FALSE;
        }
    }
    return TRUE;
}

/*
 * VgaIsPresent of BOOTVID 26300: an adapter is there when the read map and bit mask registers of the graphics
 * controller and the memory mode of the sequencer keep what is written to them. what was in them is put back. a
 * machine without the adapter reads all ones from these ports and fails the first test.
 */
static BOOLEAN vga_present(void)
{
    if (!hal_boolean(HAL_QUERY_IO_PORT_ACCESS_SUPPORTED))
        return FALSE;
    UCHAR graph_index = in_byte(GRAPH_ADDRESS);
    out_byte(GRAPH_ADDRESS, 4);
    if ((in_byte(GRAPH_ADDRESS) & 0xF) != 4)
        return FALSE;
    UCHAR read_map = in_byte(GRAPH_DATA);
    out_byte(GRAPH_DATA, 3);
    if (in_byte(GRAPH_DATA) != 3) {
        out_byte(GRAPH_DATA, 0);
        return FALSE;
    }
    out_byte(GRAPH_ADDRESS, 8);
    if ((in_byte(GRAPH_ADDRESS) & 0xF) != 8) {
        out_byte(GRAPH_ADDRESS, 4);
        out_byte(GRAPH_DATA, 0);
        return FALSE;
    }
    UCHAR bit_mask = in_byte(GRAPH_DATA);
    for (UCHAR test = 0xBB; test; test >>= 1) {
        out_byte(GRAPH_DATA, test);
        if (in_byte(GRAPH_DATA) != test) {
            out_byte(GRAPH_DATA, 0xFF);
            out_byte(GRAPH_ADDRESS, 4);
            out_byte(GRAPH_DATA, 0);
            return FALSE;
        }
    }
    out_byte(GRAPH_ADDRESS, 4);
    if (in_byte(GRAPH_DATA) != 3) {
        out_byte(GRAPH_DATA, 0);
        out_byte(GRAPH_ADDRESS, 8);
        out_byte(GRAPH_DATA, 0xFF);
        return FALSE;
    }
    out_byte(GRAPH_DATA, read_map);
    out_byte(GRAPH_ADDRESS, 8);
    out_byte(GRAPH_DATA, bit_mask);
    out_byte(GRAPH_ADDRESS, graph_index);
    UCHAR seq_index = in_byte(SEQ_ADDRESS);
    out_byte(SEQ_ADDRESS, 4);
    if ((in_byte(SEQ_ADDRESS) & 7) != 4)
        return FALSE;
    UCHAR memory_mode = in_byte(SEQ_DATA);
    out_word(SEQ_ADDRESS, 0x0100);
    out_byte(SEQ_ADDRESS, 4);
    out_byte(SEQ_DATA, memory_mode ^ 8);
    if (in_byte(SEQ_DATA) != (memory_mode ^ 8)) {
        out_byte(SEQ_DATA, 2);
        out_word(SEQ_ADDRESS, 0x0300);
        return FALSE;
    }
    out_byte(SEQ_DATA, memory_mode);
    out_word(SEQ_ADDRESS, 0x0300);
    out_byte(SEQ_ADDRESS, seq_index);
    return TRUE;
}

static PVOID map_translated(PHYSICAL_ADDRESS address, ULONG space, SIZE_T size)
{
    if (space & 1)
        return (PVOID)(ULONG_PTR)address.QuadPart;
    return MmMapIoSpaceEx(address, size, PAGE_READWRITE | PAGE_NOCACHE);
}

/*
 * VidInitialize of BOOTVID 26300. phase 0 and the hibernation resume, phase -1, look for the adapter at the ports
 * and the memory every pc has them at. later phases ask the hal for each bus that translates them. without an
 * adapter the answer is no, and the kernel then leaves every other routine here alone.
 */
BOOLEAN NTAPI VidInitialize(LONG phase, BOOLEAN set_display_mode)
{
    PHYSICAL_ADDRESS memory = {.QuadPart = VGA_MEMORY};
    if (phase == 0 || phase == -1) {
        g_register_base = nullptr;
        if (!vga_present())
            return FALSE;
        g_memory = phase == -1 ? (PVOID)(ULONG_PTR)VGA_MEMORY
                               : MmMapIoSpaceEx(memory, VGA_MEMORY_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
        return g_memory != nullptr;
    }
    if (g_memory && g_memory != (PVOID)(ULONG_PTR)VGA_MEMORY)
        MmUnmapIoSpace((PVOID)g_memory, VGA_MEMORY_SIZE);
    HAL_FIND_TRANSLATION find =
        (HAL_FIND_TRANSLATION)HalPrivateDispatchTable.Routines[HAL_FIND_BUS_ADDRESS_TRANSLATION];
    if (!find)
        return FALSE;
    ULONG_PTR context = 0;
    for (;;) {
        PHYSICAL_ADDRESS registers = {.QuadPart = 0}, translated = {.QuadPart = 0};
        ULONG space = 1;
        if (!find(registers, &space, &translated, &context, TRUE))
            return FALSE;
        g_register_base = map_translated(translated, space, VGA_REGISTERS_SIZE);
        if (!vga_present()) {
            if (!(space & 1))
                MmUnmapIoSpace(g_register_base, VGA_REGISTERS_SIZE);
            continue;
        }
        space = 0;
        if (!find(memory, &space, &translated, &context, FALSE))
            continue;
        g_memory = map_translated(translated, space, VGA_MEMORY_SIZE);
        if (set_display_mode) {
            g_x = g_y = 0;
            run_program(hal_boolean(HAL_RESET_DISPLAY) ? g_attributes_program : g_mode_program);
        }
        return TRUE;
    }
}

/* write mode 2 with read mode 1 and no color compared: a read gives all ones, a write its color to the masked bits. */
static void begin_color_writes(void)
{
    set_mode(0xA);
    out_word(SEQ_ADDRESS, SEQ_ALL_PLANES);
    out_word(GRAPH_ADDRESS, GRAPH_COLOR_DONT_CARE);
}

static void set_pixel(ULONG x, ULONG y, UCHAR color)
{
    volatile UCHAR *at = g_memory + (x >> 3) + ROW_BYTES * y;
    begin_color_writes();
    out_word(GRAPH_ADDRESS, (USHORT)((g_pixel_mask[x & 7] << 8) | 8));
    *at = color & *at;
}

void NTAPI VidSolidColorFill(ULONG left, ULONG top, ULONG right, ULONG bottom, UCHAR color)
{
    ULONG first = left >> 3, last = right >> 3, between = last - first;
    USHORT left_mask = (USHORT)((g_left_mask[left & 7] << 8) | 8);
    USHORT right_mask = (USHORT)((g_right_mask[right & 7] << 8) | 8);
    if (!between)
        left_mask &= right_mask;
    begin_color_writes();
    out_word(GRAPH_ADDRESS, left_mask);
    for (ULONG y = top; y <= bottom; y++) {
        volatile UCHAR *at = g_memory + ROW_BYTES * y + first;
        *at = color & *at;
    }
    if (!between)
        return;
    out_word(GRAPH_ADDRESS, right_mask);
    for (ULONG y = top; y <= bottom; y++) {
        volatile UCHAR *at = g_memory + ROW_BYTES * y + last;
        *at = color & *at;
    }
    if (!--between)
        return;
    out_word(GRAPH_ADDRESS, GRAPH_ALL_BITS);
    for (ULONG y = top; y <= bottom; y++) {
        volatile UCHAR *at = g_memory + ROW_BYTES * y + first + 1;
        for (ULONG i = 0; i < between; i++)
            at[i] = color;
    }
}

/* the shifts of a byte register: the count wraps at 32, and from 8 on nothing is left. */
static UCHAR shift_right(UCHAR value, ULONG count)
{
    count &= 31;
    return count >= 8 ? 0 : (UCHAR)(value >> count);
}

static UCHAR shift_left(UCHAR value, ULONG count)
{
    count &= 31;
    return count >= 8 ? 0 : (UCHAR)(value << count);
}

/* packed pixels of four bits, the left one in the high half of a byte. a plane of a row is gathered, then written. */
static void blit_packed(ULONG x, ULONG y, ULONG width, ULONG height, const UCHAR *buffer, LONG delta)
{
    ULONG first = x >> 3, last = (x + width - 1) >> 3, between = last - first;
    UCHAR left_mask = g_left_mask[x & 7], right_mask = g_right_mask[(x + width - 1) & 7];
    BOOLEAN has_last = between != 0;
    UCHAR row[96];
    if (!between)
        left_mask &= right_mask;
    else
        between--;
    volatile UCHAR *line = g_memory + first + ROW_BYTES * y;
    set_mode(0);
    for (; height; height--, line += ROW_BYTES, buffer += delta) {
        for (ULONG plane = 0; plane < 4; plane++) {
            const UCHAR *source = buffer;
            UCHAR bit = (UCHAR)(1 << plane), mask = g_pixel_mask[x & 7];
            ULONG at = first;
            row[at] = 0;
            for (ULONG i = 0; i < width; i++) {
                if ((i & 1 ? *source++ : *source >> 4) & bit)
                    row[at] |= mask;
                mask >>= 1;
                if (!mask) {
                    mask = 0x80;
                    row[++at] = 0;
                }
            }
            volatile UCHAR *to = line;
            at = first;
            out_word(SEQ_ADDRESS, (USHORT)((0x100 << plane) | 2));
            out_word(GRAPH_ADDRESS, (USHORT)((left_mask << 8) | 8));
            *to = row[at++] | (*to & (UCHAR)~left_mask);
            to++;
            if (between) {
                out_word(GRAPH_ADDRESS, GRAPH_ALL_BITS);
                for (ULONG i = 0; i < between; i++)
                    *to++ = row[at++];
            }
            if (has_last) {
                out_word(GRAPH_ADDRESS, (USHORT)((right_mask << 8) | 8));
                *to = row[at] | (*to & (UCHAR)~right_mask);
            }
        }
    }
}

/*
 * one bit a pixel: the bits go to the fourth plane, the other three are cleared. windows shifts by the whole left
 * edge and joins the edge masks when both ends fall in one stretch of 256 pixels, so the picture lands whole only
 * at a left edge on a byte or below 8. it also leaves the bit mask as the last drawing set it. the same is done here.
 */
static void blit_mono(ULONG x, ULONG y, ULONG width, ULONG height, const UCHAR *buffer, LONG delta)
{
    ULONG last = x + width - 1;
    UCHAR right_mask = g_right_mask[last & 7], left_mask = g_left_mask[x & 7];
    if (!((x ^ last) & 0xFFFFFF00))
        left_mask &= right_mask;
    volatile UCHAR *line = g_memory + (x >> 3) + ROW_BYTES * y;
    set_mode(0);
    for (; height; height--, line += ROW_BYTES, buffer += delta) {
        for (ULONG plane = 1; plane < 16; plane <<= 1) {
            UCHAR on = plane & 8 ? 0xFF : 0;
            volatile UCHAR *to = line;
            const UCHAR *source = buffer;
            out_word(SEQ_ADDRESS, (USHORT)((plane << 8) | 2));
            if (x & 7) {
                *to = (*to & (UCHAR)~left_mask) | (on & shift_right(*source, x));
                to++;
                ULONG left = width + x - 8;
                for (; left > 7; left -= 8, to++, source++)
                    *to = on & (shift_left(source[0], 8 - x) | shift_right(source[1], x));
                if (left)
                    *to = (*to & (UCHAR)~right_mask) | (on & shift_left(*source, 8 - x));
                continue;
            }
            ULONG left = width;
            for (; left > 7; left -= 8)
                *to++ = on & *source++;
            if (left)
                *to = (*to & (UCHAR)~right_mask) | (on & *source);
        }
    }
}

/* a picture is cut at the right and bottom edges of the screen. one that starts outside is not drawn. */
static void blit(ULONG x, ULONG y, ULONG width, ULONG height, const UCHAR *buffer, ULONG bits, LONG delta)
{
    if (x >= SCREEN_WIDTH || y >= SCREEN_HEIGHT || !width || !height)
        return;
    if (x + width - 1 >= SCREEN_WIDTH)
        width = SCREEN_WIDTH - x;
    if (y + height - 1 >= SCREEN_HEIGHT)
        height = SCREEN_HEIGHT - y;
    if (bits == 4)
        blit_packed(x, y, width, height, buffer, delta);
    else
        blit_mono(x, y, width, height, buffer, delta);
}

/*
 * RleBitBlt of BOOTVID 26300: a run length coded picture of four bits a pixel, drawn from its bottom row up. a
 * count and a byte of two colors is a run, a zero count leads an end of row, the end of the picture, a move, or
 * pixels given one by one and padded to a word.
 */
static void blit_rle(ULONG x, ULONG y, ULONG width, ULONG height, const UCHAR *data)
{
    if (x >= SCREEN_WIDTH || y >= SCREEN_HEIGHT || !width || !height)
        return;
    if (x + width - 1 >= SCREEN_WIDTH)
        width = SCREEN_WIDTH - x;
    if (y + height - 1 >= SCREEN_HEIGHT)
        height = SCREEN_HEIGHT - y;
    ULONG row = y + height - 1, at = x;
    for (;;) {
        ULONG count = data[0], code = data[1];
        data += 2;
        if (count) {
            UCHAR high = (UCHAR)(code >> 4), low = code & 0xF;
            if (at + count > x + width)
                count = x + width - at;
            if (high == low) {
                VidSolidColorFill(at, row, at + count - 1, row, high);
                at += count;
                continue;
            }
            for (; count > 1; count -= 2, at += 2) {
                set_pixel(at, row, high);
                set_pixel(at + 1, row, low);
            }
            if (count)
                set_pixel(at++, row, high);
        } else if (code == 0) {
            row--;
            at = x;
        } else if (code == 1) {
            return;
        } else if (code == 2) {
            at += data[0];
            row -= data[1];
            data += 2;
        } else {
            LONG skipped = 0;
            if (at + code > x + width) {
                skipped = (LONG)(code + at - x - width);
                code = width - (at - x);
            }
            for (; code > 1; code -= 2, at += 2, data++) {
                set_pixel(at, row, *data >> 4);
                set_pixel(at + 1, row, *data & 0xF);
            }
            if (code) {
                set_pixel(at++, row, *data++ >> 4);
                skipped--;
            }
            if (skipped > 0)
                data += ((ULONG)(skipped - 1) >> 1) + 1;
            if ((ULONG_PTR)data & 1)
                data++;
        }
    }
}

/*
 * a device independent bitmap of at most four bits a pixel: its colors go to the dac, then its bits to the screen.
 * a picture stored bottom up is walked from its last row back.
 */
void NTAPI VidBitBlt(BITMAP_HEADER *bitmap, ULONG x, ULONG y)
{
    const ULONG *palette = (const ULONG *)((const UCHAR *)bitmap + bitmap->Size);
    ULONG colors = bitmap->ClrUsed ? bitmap->ClrUsed : 16, i = 0;
    do {
        ULONG color = palette[i];
        out_byte(DAC_INDEX, (UCHAR)i);
        out_byte(DAC_DATA, (UCHAR)(color >> 16) >> 2);
        out_byte(DAC_DATA, (UCHAR)(color >> 8) >> 2);
        out_byte(DAC_DATA, (UCHAR)color >> 2);
    } while (++i < colors);
    ULONG bits = bitmap->BitCount;
    if (bits * bitmap->Planes > 4)
        return;
    ULONG width = (ULONG)bitmap->Width;
    const UCHAR *data = (const UCHAR *)bitmap + BITMAP_BITS;
    LONG delta = (LONG)(((bits * width + 31) >> 3) & ~3u);
    if (bitmap->Compression == BITMAP_RLE4) {
        if (width && bitmap->Height)
            blit_rle(x, y, width, (ULONG)bitmap->Height, data);
        return;
    }
    LONG height = bitmap->Height;
    if (height >= 0) {
        data += (LONG_PTR)delta * (height - 1);
        delta = -delta;
    } else {
        height = -height;
        bitmap->Height = height;
    }
    if (width && height)
        blit(x, y, width, (ULONG)height, data, bits, delta);
}

/* packed pixels from a buffer whose rows follow each other with nothing between. */
void NTAPI VidBitBltEx(ULONG x, ULONG y, ULONG width, ULONG height, const UCHAR *buffer)
{
    blit(x, y, width, height, buffer, 4, (LONG)((width + 1) >> 1));
}

void NTAPI VidBufferToScreenBlt(const UCHAR *buffer, ULONG x, ULONG y, ULONG width, ULONG height, ULONG delta)
{
    if (width && height)
        blit(x, y, width, height, buffer, 4, (LONG)delta);
}

/* the other way: each plane is read through the read map and its bits are spread into packed pixels. */
void NTAPI VidScreenToBufferBlt(PUCHAR buffer, ULONG x, ULONG y, ULONG width, ULONG height, ULONG delta)
{
    ULONG first = x >> 3, last = (x + width - 1) >> 3, shift = x & 7;
    memset(buffer, 0, (SIZE_T)delta * height);
    for (ULONG plane = 0; plane < 4; plane++) {
        volatile UCHAR *line = g_memory + first + ROW_BYTES * y;
        PUCHAR row = buffer;
        set_mode(0);
        out_word(GRAPH_ADDRESS, (USHORT)((plane << 8) | 4));
        for (ULONG i = 0; i < height; i++, line += ROW_BYTES, row += delta) {
            volatile UCHAR *source = line;
            UCHAR current = *source++;
            PUCHAR to = row;
            for (ULONG at = first; at <= last; at++, to += sizeof(ULONG)) {
                UCHAR next = *source++, pixels = (UCHAR)((current << shift) | (next >> (8 - shift)));
                ULONG spread = (g_spread[pixels >> 4] | (g_spread[pixels & 0xF] << 16)) << plane, packed;
                memcpy(&packed, to, sizeof(packed));
                packed |= spread;
                memcpy(to, &packed, sizeof(packed));
                current = next;
            }
        }
    }
}

void NTAPI VidResetDisplay(BOOLEAN set_display_mode)
{
    g_x = g_y = 0;
    if (set_display_mode && !hal_boolean(HAL_RESET_DISPLAY))
        run_program(g_mode_program);
    run_program(g_attributes_program);
    for (ULONG i = 0; i < RTL_NUMBER_OF(g_reset_palette); i++) {
        out_byte(DAC_INDEX, (UCHAR)i);
        out_byte(DAC_DATA, g_reset_palette[i][0]);
        out_byte(DAC_DATA, g_reset_palette[i][1]);
        out_byte(DAC_DATA, g_reset_palette[i][2]);
    }
    VidSolidColorFill(0, 0, SCREEN_WIDTH - 1, SCREEN_HEIGHT - 1, 0);
}

/* the bit mask is left open for whoever takes the adapter next. */
void NTAPI VidCleanUp(void)
{
    out_byte(GRAPH_ADDRESS, 8);
    out_byte(GRAPH_DATA, 0xFF);
}

void NTAPI VidSetScrollRegion(ULONG left, ULONG top, ULONG right, ULONG bottom)
{
    g_scroll_left = left;
    g_scroll_top = top;
    g_scroll_right = right;
    g_scroll_bottom = bottom;
    g_x = left;
    g_y = top;
}

ULONG NTAPI VidSetTextColor(ULONG color)
{
    ULONG old = g_text_color;
    g_text_color = color;
    return old;
}

/* write mode 1 moves all four planes of a byte at once through the latches. */
static void begin_copies(void)
{
    out_word(SEQ_ADDRESS, SEQ_ALL_PLANES);
    out_word(GRAPH_ADDRESS, GRAPH_ALL_BITS);
    set_mode(1);
}

/* a text row is kept in the memory below the screen, so a line written over after a carriage return comes back. */
static void preserve_row(BOOLEAN restore)
{
    volatile UCHAR *line = g_memory + ROW_BYTES * g_y, *saved = g_memory + ROW_BYTES * SCREEN_HEIGHT;
    volatile UCHAR *to = restore ? line : saved, *from = restore ? saved : line;
    begin_copies();
    for (ULONG i = 0; i < ROW_BYTES * LINE_HEIGHT; i++)
        to[i] = from[i];
}

static void scroll(void)
{
    ULONG first = g_scroll_left >> 3, last = g_scroll_right >> 3;
    volatile UCHAR *to = g_memory + first + ROW_BYTES * g_scroll_top, *from = to + ROW_BYTES * LINE_HEIGHT;
    begin_copies();
    for (ULONG y = g_scroll_top; y <= g_scroll_bottom; y++, to += ROW_BYTES, from += ROW_BYTES)
        for (ULONG at = first; at <= last; at++)
            to[at - first] = from[at - first];
}

static UCHAR glyph_row(UCHAR character, ULONG row)
{
    if (character < GLYPH_FIRST || character >= GLYPH_FIRST + RTL_NUMBER_OF(g_glyphs) || row < GLYPH_TOP ||
        row >= GLYPH_TOP + GLYPH_ROWS)
        return 0;
    const UCHAR *columns = g_glyphs[character - GLYPH_FIRST];
    UCHAR bits = 0;
    for (ULONG i = 0; i < 5; i++)
        if (columns[i] & (1 << (row - GLYPH_TOP)))
            bits |= 0x40 >> i;
    return bits;
}

/* a background of 16 or more leaves what is under the letter. */
static void display_character(UCHAR character, ULONG x, ULONG y, ULONG color, ULONG background)
{
    for (ULONG row = 0; row < CHAR_HEIGHT; row++) {
        UCHAR bits = glyph_row(character, row);
        for (ULONG i = 0; i < CHAR_WIDTH; i++) {
            if (bits & (0x80 >> i))
                set_pixel(x + i, y + row, (UCHAR)color);
            else if (background < 16)
                set_pixel(x + i, y + row, (UCHAR)background);
        }
    }
}

/*
 * text in the scroll region, in the text color over what is there. a line feed moves down and scrolls at the bottom,
 * a carriage return alone goes back to the left edge to write the line again.
 */
void NTAPI VidDisplayString(const UCHAR *string)
{
    for (; *string; string++) {
        if (*string == '\n') {
            g_y += LINE_HEIGHT;
            if (g_y >= g_scroll_bottom) {
                scroll();
                g_y -= LINE_HEIGHT;
                preserve_row(TRUE);
            }
            g_x = g_scroll_left;
            preserve_row(FALSE);
        } else if (*string == '\r') {
            g_x = g_scroll_left;
            if (string[1] != '\n')
                g_restore_row = TRUE;
        } else {
            if (g_restore_row) {
                preserve_row(TRUE);
                g_restore_row = FALSE;
            }
            display_character(*string, g_x, g_y, g_text_color, 16);
            g_x += CHAR_WIDTH;
            if (g_x > g_scroll_right) {
                g_y += LINE_HEIGHT;
                if (g_y > g_scroll_bottom) {
                    scroll();
                    g_y -= LINE_HEIGHT;
                    preserve_row(TRUE);
                }
                g_x = g_scroll_left;
            }
        }
    }
}

NTSTATUS NTAPI DllInitialize(PUNICODE_STRING registry)
{
    (void)registry;
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DllUnload(void)
{
    return STATUS_SUCCESS;
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    (void)driver;
    (void)registry;
    return STATUS_SUCCESS;
}
