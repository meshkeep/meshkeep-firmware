// microSD: one contiguous file, MESHKEEP.STO, allocated once at full size on
// the FAT card, then read and written by sector through the card driver, so
// the file system is never written again (spec depot-store.md). 64 KB
// blocks, program unit 512 (the sector). Erase does nothing and every range
// is blank (the core relies on its CRCs, not on erased bytes).
//
// The card is on its own SPI bus: the global SPI (FSPI on the ESP32-S3),
// since the radio's SPIClass takes HSPI. Pins: MESHKEEP_SD_SCK, _MISO, _MOSI,
// _CS; MESHKEEP_SD_HOLD_HIGH names another chip select on the bus to keep
// high (-1 for none).
#if defined(MESHKEEP_STORE_SD)

#if !defined(ESP32)
#error "MESHKEEP_STORE_SD is for ESP32 boards"
#endif

#include <Arduino.h>
#include <SPI.h>
#include <sd_diskio.h>
#include <stdio.h>
#include <string.h>

#include "ff.h"  // before diskio.h, which uses its types
#include "diskio.h"

#include "blockdev.h"

#ifndef MESHKEEP_SD_HOLD_HIGH
#define MESHKEEP_SD_HOLD_HIGH -1
#endif
#ifndef MESHKEEP_SD_HZ
#define MESHKEEP_SD_HZ 20000000
#endif
#ifndef MESHKEEP_SD_STORE_MB
#define MESHKEEP_SD_STORE_MB 16
#endif

static const uint32_t SECTOR = 512;
static const uint32_t BLOCK = 64 * 1024;
static const uint32_t STORE_BYTES = (uint32_t)MESHKEEP_SD_STORE_MB * 1024 * 1024;
// Written into the file's first sector when it is made, before the core owns
// it; read back through the file system and the raw driver to prove the
// sector arithmetic.
static const char MARKER[] = "Meshkeep depot store. Do not edit or defragment.\n";

static uint8_t pdrv = 0xFF;
static uint32_t first_sector;
static bool located;  // first_sector is valid
static char desc[48];
static uint8_t sec[SECTOR];

static int32_t sd_read(void *, uint32_t block, uint32_t off, uint8_t *buf, size_t len) {
  uint32_t pos = block * BLOCK + off;
  if (pos + len > STORE_BYTES) return -1;
  while (len > 0) {
    uint32_t s = pos / SECTOR, skip = pos % SECTOR;
    uint32_t n = SECTOR - skip;
    if (n > len) n = (uint32_t)len;
    if (skip == 0 && n == SECTOR) {
      if (!sd_read_raw(pdrv, buf, first_sector + s)) return -1;
    } else {
      if (!sd_read_raw(pdrv, sec, first_sector + s)) return -1;
      memcpy(buf, sec + skip, n);
    }
    buf += n;
    pos += n;
    len -= n;
  }
  return 0;
}

static int32_t sd_prog(void *, uint32_t block, uint32_t off, const uint8_t *data, size_t len) {
  uint32_t pos = block * BLOCK + off;
  if (pos % SECTOR != 0 || len % SECTOR != 0 || pos + len > STORE_BYTES) return -1;
  for (uint32_t i = 0; i < len; i += SECTOR) {
    memcpy(sec, data + i, SECTOR);  // the driver takes a non-const buffer
    if (!sd_write_raw(pdrv, sec, first_sector + (pos + i) / SECTOR)) return -1;
  }
  return 0;
}

static int32_t sd_erase(void *, uint32_t) {
  return 0;
}

// Selecting the card waits until it is no longer busy.
static int32_t sd_sync(void *) {
  return disk_ioctl(pdrv, CTRL_SYNC, NULL) == RES_OK ? 0 : -1;
}

static int32_t sd_blank(void *, uint32_t, uint32_t, uint32_t) {
  return 1;
}

static bool fail(char *why, size_t why_len, const char *msg) {
  snprintf(why, why_len, "%s", msg);
  return false;
}

// Creates the file at full size. f_lseek past the end of a file open for
// writing allocates clusters; on a card with free space in one run, FatFs
// gives them in order.
static bool create(const char *path, char *why, size_t why_len) {
  FIL f;
  if (f_open(&f, path, FA_CREATE_NEW | FA_WRITE) != FR_OK) return fail(why, why_len, "cannot create MESHKEEP.STO");
  memset(sec, 0xFF, sizeof sec);
  memcpy(sec, MARKER, sizeof MARKER - 1);
  UINT w = 0;
  bool ok = f_write(&f, sec, SECTOR, &w) == FR_OK && w == SECTOR;
  ok = ok && f_lseek(&f, STORE_BYTES) == FR_OK && f_tell(&f) == STORE_BYTES;
  ok = f_close(&f) == FR_OK && ok;
  if (!ok) {
    f_unlink(path);
    return fail(why, why_len, "card too full for the 16 MB store");
  }
  return true;
}

// Opens the file, checks it is whole and in one run of clusters, and finds
// its first sector.
static bool locate(const char *path, char *why, size_t why_len) {
  FIL f;
  if (f_open(&f, path, FA_READ) != FR_OK) return fail(why, why_len, "cannot open MESHKEEP.STO");
  bool ok = false;
  do {
    if (f_size(&f) != STORE_BYTES) {
      fail(why, why_len, "MESHKEEP.STO has the wrong size: delete it");
      break;
    }
    FATFS *fs = f.obj.fs;
    DWORD clust_bytes = (DWORD)fs->csize * SECTOR;
    DWORD start = f.obj.sclust;
    bool contiguous = start >= 2;
    for (DWORD k = 1; contiguous && k * clust_bytes < STORE_BYTES; k++) {
      // One byte into cluster k: at an exact boundary FatFs still points at
      // the cluster before.
      if (f_lseek(&f, k * clust_bytes + 1) != FR_OK || f.clust != start + k) contiguous = false;
    }
    if (!contiguous) {
      fail(why, why_len, "MESHKEEP.STO is fragmented: delete it on a freshly formatted card");
      break;
    }
    first_sector = (uint32_t)(fs->database + (DWORD)(start - 2) * fs->csize);
    // The first sector through the file system and through the raw driver
    // must be the same bytes.
    static uint8_t via_fs[SECTOR];
    UINT r = 0;
    if (f_lseek(&f, 0) != FR_OK || f_read(&f, via_fs, SECTOR, &r) != FR_OK || r != SECTOR ||
        !sd_read_raw(pdrv, sec, first_sector) || memcmp(via_fs, sec, SECTOR) != 0) {
      fail(why, why_len, "MESHKEEP.STO sector check failed");
      break;
    }
    located = true;
    ok = true;
  } while (0);
  f_close(&f);
  return ok;
}

bool mk_blockdev_open(mk_storage_ops *ops, char *why, size_t why_len) {
  if (MESHKEEP_SD_HOLD_HIGH >= 0) {
    pinMode(MESHKEEP_SD_HOLD_HIGH, OUTPUT);
    digitalWrite(MESHKEEP_SD_HOLD_HIGH, HIGH);
  }
  SPI.begin(MESHKEEP_SD_SCK, MESHKEEP_SD_MISO, MESHKEEP_SD_MOSI, MESHKEEP_SD_CS);
  pdrv = sdcard_init(MESHKEEP_SD_CS, &SPI, MESHKEEP_SD_HZ);
  if (pdrv == 0xFF) return fail(why, why_len, "no microSD card");
  if (!sdcard_mount(pdrv, "/sd", 2, false)) {
    sdcard_uninit(pdrv);
    pdrv = 0xFF;
    return fail(why, why_len, "microSD card is not FAT formatted");
  }
  char path[20];
  snprintf(path, sizeof path, "%u:/MESHKEEP.STO", (unsigned)pdrv);
  FILINFO info;
  bool created = false;
  if (f_stat(path, &info) == FR_NO_FILE) {
    if (!create(path, why, why_len)) return false;
    created = true;
  }
  if (!locate(path, why, why_len)) return false;
  if (created) {
    // New clusters keep whatever the card held, which could include
    // segments of an earlier MESHKEEP.STO. Blank every block's header;
    // block 0 holds the marker, which is not a header either.
    memset(sec, 0xFF, sizeof sec);
    for (uint32_t b = 1; b < STORE_BYTES / BLOCK; b++) {
      if (!sd_write_raw(pdrv, sec, first_sector + b * (BLOCK / SECTOR))) return fail(why, why_len, "cannot write MESHKEEP.STO");
    }
  }
  ops->ctx = NULL;
  ops->block_size = BLOCK;
  ops->block_count = STORE_BYTES / BLOCK;
  ops->prog_size = SECTOR;
  ops->read = sd_read;
  ops->prog = sd_prog;
  ops->erase = sd_erase;
  ops->sync = sd_sync;
  ops->blank = sd_blank;
  snprintf(desc, sizeof desc, "microSD MESHKEEP.STO %u MB", (unsigned)MESHKEEP_SD_STORE_MB);
  return true;
}

int32_t mk_blockdev_wipe(void) {
  if (!located) return -1;
  memset(sec, 0xFF, sizeof sec);
  for (uint32_t b = 0; b < STORE_BYTES / BLOCK; b++) {
    if (!sd_write_raw(pdrv, sec, first_sector + b * (BLOCK / SECTOR))) return -1;
  }
  return sd_sync(NULL);
}

const char *mk_blockdev_describe(void) {
  return desc;
}

#endif
