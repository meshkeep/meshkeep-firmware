// nRF52840 external NOR flash, driven raw through the QSPI peripheral's
// registers (no LittleFS, no nrfx driver, no interrupt): the RAK15001 on a
// RAK4631, the on-board chip on a T1000-E. The chip is identified by its JEDEC
// ID and the whole chip is the device: 4 KB blocks (sector erase), program
// unit 4. Single-line read and page program only, so IO2 and IO3 may be left
// unconnected and the chip's quad-enable bit is never touched. With quad
// enable off, IO3 is the chip's HOLD# or RESET# line, so it must not share a
// pin with anything that drives it low (why the T1000-E, whose IO3 meets the
// LR1110's DIO1, has no store build until checked on hardware).
//
// Pins: MESHKEEP_QSPI_SCK, _CS, _IO0 to _IO3 (-1 for not connected) and
// MESHKEEP_QSPI_POWER (a pin driven high to power the chip, -1 for none),
// else the variant's PIN_QSPI_* pins. All in Arduino pin numbers.
#if defined(MESHKEEP_STORE_QSPI)

#if !defined(NRF52_PLATFORM)
#error "MESHKEEP_STORE_QSPI is for nRF52 boards"
#endif

#include <Arduino.h>
#include <nrf.h>
#include <stdio.h>
#include <string.h>

#include "blockdev.h"

#ifndef MESHKEEP_QSPI_SCK
#define MESHKEEP_QSPI_SCK PIN_QSPI_SCK
#define MESHKEEP_QSPI_CS PIN_QSPI_CS
#define MESHKEEP_QSPI_IO0 PIN_QSPI_IO0
#define MESHKEEP_QSPI_IO1 PIN_QSPI_IO1
#define MESHKEEP_QSPI_IO2 PIN_QSPI_IO2
#define MESHKEEP_QSPI_IO3 PIN_QSPI_IO3
#endif
#ifndef MESHKEEP_QSPI_POWER
#define MESHKEEP_QSPI_POWER -1
#endif
// On the RAK4631 the power pin is WB_IO2, the 3V3_S slot rail, which
// GPS_RAIL_POWER_CONTROL switches off with the GPS.
#if defined(MESHKEEP_QSPI_POWER_IS_SLOT_RAIL) && defined(GPS_RAIL_POWER_CONTROL)
#error "GPS_RAIL_POWER_CONTROL would cut the store's power"
#endif

static const uint32_t BLOCK = 4096;
static const uint32_t PAGE = 256;
// Bounds every wait on the peripheral or the chip. A 4 KB sector erase takes
// at most a few hundred ms; this is several seconds at 64 MHz.
static const uint32_t SPIN = 200000000UL;

static uint32_t chip_bytes;
static char desc[48];
// DMA needs word-aligned RAM.
static uint32_t bounce[PAGE / 4];

static uint32_t psel(int pin) {
  if (pin < 0) return 0xFFFFFFFFUL;  // disconnected
  return g_ADigitalPinMap[pin];
}

static bool wait_ready(void) {
  for (uint32_t i = 0; i < SPIN; i++) {
    if (NRF_QSPI->EVENTS_READY) {
      NRF_QSPI->EVENTS_READY = 0;
      return true;
    }
  }
  return false;
}

// A custom instruction: opcode, then `n` data bytes (0 to 8) out of `out` and
// back into `in`.
static bool cinstr(uint8_t opcode, uint8_t n, const uint8_t *out, uint8_t *in, bool wren) {
  uint8_t d[8] = {0};
  if (out != NULL) memcpy(d, out, n);
  NRF_QSPI->CINSTRDAT0 = (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24;
  NRF_QSPI->CINSTRDAT1 = (uint32_t)d[4] | (uint32_t)d[5] << 8 | (uint32_t)d[6] << 16 | (uint32_t)d[7] << 24;
  NRF_QSPI->EVENTS_READY = 0;
  NRF_QSPI->CINSTRCONF = (uint32_t)opcode << QSPI_CINSTRCONF_OPCODE_Pos |
                         (uint32_t)(n + 1) << QSPI_CINSTRCONF_LENGTH_Pos |
                         QSPI_CINSTRCONF_LIO2_Msk | QSPI_CINSTRCONF_LIO3_Msk |
                         (wren ? QSPI_CINSTRCONF_WREN_Msk : 0);
  if (!wait_ready()) return false;
  if (in != NULL) {
    uint32_t a = NRF_QSPI->CINSTRDAT0, b = NRF_QSPI->CINSTRDAT1;
    for (uint8_t i = 0; i < n; i++) in[i] = (uint8_t)((i < 4 ? a >> (8 * i) : b >> (8 * (i - 4))) & 0xFF);
  }
  return true;
}

// Polls the status register until write-in-progress clears.
static bool wait_idle(void) {
  for (uint32_t i = 0; i < SPIN / 1000; i++) {
    uint8_t sr = 0xFF;
    if (!cinstr(0x05, 1, NULL, &sr, false)) return false;
    if ((sr & 0x01) == 0) return true;
  }
  return false;
}

// One aligned transfer of at most PAGE bytes through the bounce buffer.
static bool read_words(uint32_t addr, uint32_t len) {
  NRF_QSPI->READ.SRC = addr;
  NRF_QSPI->READ.DST = (uint32_t)bounce;
  NRF_QSPI->READ.CNT = len;
  NRF_QSPI->EVENTS_READY = 0;
  NRF_QSPI->TASKS_READSTART = 1;
  return wait_ready();
}

static int32_t q_read(void *, uint32_t block, uint32_t off, uint8_t *buf, size_t len) {
  uint32_t addr = block * BLOCK + off;
  if (addr + len > chip_bytes) return -1;
  while (len > 0) {
    uint32_t start = addr & ~3UL;
    uint32_t skip = addr - start;
    uint32_t want = skip + (uint32_t)len;
    if (want > PAGE) want = PAGE;
    uint32_t words = (want + 3) & ~3UL;
    if (!read_words(start, words)) return -1;
    uint32_t got = want - skip;
    memcpy(buf, (const uint8_t *)bounce + skip, got);
    buf += got;
    addr += got;
    len -= got;
  }
  return 0;
}

static int32_t q_prog(void *, uint32_t block, uint32_t off, const uint8_t *data, size_t len) {
  uint32_t addr = block * BLOCK + off;
  if ((addr & 3) != 0 || (len & 3) != 0 || addr + len > chip_bytes) return -1;
  while (len > 0) {
    // Never cross a page: page program wraps within it.
    uint32_t n = PAGE - (addr % PAGE);
    if (n > len) n = (uint32_t)len;
    memcpy(bounce, data, n);
    NRF_QSPI->WRITE.DST = addr;
    NRF_QSPI->WRITE.SRC = (uint32_t)bounce;
    NRF_QSPI->WRITE.CNT = n;
    NRF_QSPI->EVENTS_READY = 0;
    NRF_QSPI->TASKS_WRITESTART = 1;
    if (!wait_ready() || !wait_idle()) return -1;
    data += n;
    addr += n;
    len -= n;
  }
  return 0;
}

static int32_t q_erase(void *, uint32_t block) {
  if ((block + 1) * BLOCK > chip_bytes) return -1;
  NRF_QSPI->ERASE.PTR = block * BLOCK;
  NRF_QSPI->ERASE.LEN = QSPI_ERASE_LEN_LEN_4KB;
  NRF_QSPI->EVENTS_READY = 0;
  NRF_QSPI->TASKS_ERASESTART = 1;
  return wait_ready() && wait_idle() ? 0 : -1;
}

static int32_t q_sync(void *) {
  return wait_idle() ? 0 : -1;
}

bool mk_blockdev_open(mk_storage_ops *ops, char *why, size_t why_len) {
  if (MESHKEEP_QSPI_POWER >= 0) {
    pinMode(MESHKEEP_QSPI_POWER, OUTPUT);
    digitalWrite(MESHKEEP_QSPI_POWER, HIGH);
    delay(5);  // power-up time before the first command, 3 ms or less on common parts
  }
  NRF_QSPI->ENABLE = 0;
  NRF_QSPI->PSEL.SCK = psel(MESHKEEP_QSPI_SCK);
  NRF_QSPI->PSEL.CSN = psel(MESHKEEP_QSPI_CS);
  NRF_QSPI->PSEL.IO0 = psel(MESHKEEP_QSPI_IO0);
  NRF_QSPI->PSEL.IO1 = psel(MESHKEEP_QSPI_IO1);
  NRF_QSPI->PSEL.IO2 = psel(MESHKEEP_QSPI_IO2);
  NRF_QSPI->PSEL.IO3 = psel(MESHKEEP_QSPI_IO3);
  // Fast read and page program on one line, 24-bit addresses, 256-byte pages.
  NRF_QSPI->IFCONFIG0 = QSPI_IFCONFIG0_READOC_FASTREAD << QSPI_IFCONFIG0_READOC_Pos |
                        QSPI_IFCONFIG0_WRITEOC_PP << QSPI_IFCONFIG0_WRITEOC_Pos |
                        QSPI_IFCONFIG0_ADDRMODE_24BIT << QSPI_IFCONFIG0_ADDRMODE_Pos |
                        QSPI_IFCONFIG0_PPSIZE_256Bytes << QSPI_IFCONFIG0_PPSIZE_Pos;
  // 8 MHz (32 MHz / (3 + 1)), SPI mode 0, one SCK of CS setup.
  NRF_QSPI->IFCONFIG1 = 1UL << QSPI_IFCONFIG1_SCKDELAY_Pos | 3UL << QSPI_IFCONFIG1_SCKFREQ_Pos;
  NRF_QSPI->ENABLE = 1;
  NRF_QSPI->EVENTS_READY = 0;
  NRF_QSPI->TASKS_ACTIVATE = 1;
  if (!wait_ready()) {
    snprintf(why, why_len, "QSPI did not start");
    return false;
  }
  cinstr(0xAB, 0, NULL, NULL, false);  // release from deep power-down
  delay(1);
  uint8_t id[3] = {0, 0, 0};
  if (!cinstr(0x9F, 3, NULL, id, false)) {
    snprintf(why, why_len, "flash did not answer");
    return false;
  }
  // Manufacturer, type, capacity as log2 of bytes. 0x00 and 0xFF mean no chip.
  if (id[0] == 0x00 || id[0] == 0xFF || id[2] < 0x14 || id[2] > 0x18) {
    snprintf(why, why_len, "no flash chip: JEDEC ID %02X %02X %02X", id[0], id[1], id[2]);
    return false;
  }
  chip_bytes = 1UL << id[2];
  if (!wait_idle()) {
    snprintf(why, why_len, "flash stays busy");
    return false;
  }
  ops->ctx = NULL;
  ops->block_size = BLOCK;
  ops->block_count = chip_bytes / BLOCK;
  ops->prog_size = 4;
  ops->read = q_read;
  ops->prog = q_prog;
  ops->erase = q_erase;
  ops->sync = q_sync;
  ops->blank = NULL;  // NOR: the core reads and looks for 0xFF
  snprintf(desc, sizeof desc, "QSPI flash %02X%02X%02X %lu KB", id[0], id[1], id[2],
           (unsigned long)(chip_bytes / 1024));
  return true;
}

int32_t mk_blockdev_wipe(void) {
  if (chip_bytes == 0) return -1;
  NRF_QSPI->ERASE.PTR = 0;
  NRF_QSPI->ERASE.LEN = QSPI_ERASE_LEN_LEN_All;  // chip erase
  NRF_QSPI->EVENTS_READY = 0;
  NRF_QSPI->TASKS_ERASESTART = 1;
  if (!wait_ready()) return -1;
  // A 2 MB chip erase takes up to about 25 s on common parts.
  unsigned long start = millis();
  while (millis() - start < 60000UL) {
    uint8_t sr = 0xFF;
    if (!cinstr(0x05, 1, NULL, &sr, false)) return -1;
    if ((sr & 0x01) == 0) return 0;
    delay(10);
  }
  return -1;
}

const char *mk_blockdev_describe(void) {
  return desc;
}

#endif
