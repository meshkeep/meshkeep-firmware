// Depot store self-test image (meshkeep-spec#71): opens the board's store
// device and, on serial commands, writes a pattern to its last block, syncs,
// and after a power cycle reads it back. The radio is never started, so this
// image cannot transmit. Procedure in meshkeep/depot/README.md.
//
//   info    device and geometry
//   write   erase the last block, write the pattern, sync
//   read    read the last block back and check the pattern
//   wipe    the DEPOT_RESET wipe of the whole device; read then finds no pattern
#include <Arduino.h>
#include <string.h>
#include <target.h>

#include "blockdev.h"

static mk_storage_ops dev;
static bool dev_ok;
static char line[32];
static size_t line_len;

// Pattern byte i of a block written with tag t.
static uint8_t pattern(uint32_t t, uint32_t i) {
  uint32_t x = (i + 1) * 2654435761UL ^ t;
  return (uint8_t)(x >> 13);
}

static const uint32_t CHUNK = 512;
static uint8_t buf[CHUNK];

static void cmd_info() {
  if (!dev_ok) {
    Serial.println("store: none");
    return;
  }
  Serial.printf("store: %s, %lu blocks of %lu bytes, program unit %lu\r\n", mk_blockdev_describe(),
                (unsigned long)dev.block_count, (unsigned long)dev.block_size, (unsigned long)dev.prog_size);
}

static void cmd_write() {
  uint32_t block = dev.block_count - 1;
  uint32_t tag = (uint32_t)micros();
  if (dev.erase(dev.ctx, block) != 0) {
    Serial.println("write: erase failed");
    return;
  }
  for (uint32_t off = 0; off < dev.block_size; off += CHUNK) {
    for (uint32_t i = 0; i < CHUNK; i++) buf[i] = pattern(tag, off + i);
    if (off == 0) {
      memcpy(buf, "MKTEST", 6);
      memcpy(buf + 8, &tag, 4);
    }
    if (dev.prog(dev.ctx, block, off, buf, CHUNK) != 0) {
      Serial.printf("write: program failed at %lu\r\n", (unsigned long)off);
      return;
    }
  }
  if (dev.sync(dev.ctx) != 0) {
    Serial.println("write: sync failed");
    return;
  }
  Serial.printf("write: block %lu tag %08lX synced. Power-cycle, then send read\r\n", (unsigned long)block,
                (unsigned long)tag);
}

static void cmd_read() {
  uint32_t block = dev.block_count - 1;
  uint32_t tag = 0;
  for (uint32_t off = 0; off < dev.block_size; off += CHUNK) {
    if (dev.read(dev.ctx, block, off, buf, CHUNK) != 0) {
      Serial.printf("read: failed at %lu\r\n", (unsigned long)off);
      return;
    }
    uint32_t from = 0;
    if (off == 0) {
      if (memcmp(buf, "MKTEST", 6) != 0) {
        Serial.println("read: no test pattern in the last block");
        return;
      }
      memcpy(&tag, buf + 8, 4);
      from = 12;
    }
    for (uint32_t i = from; i < CHUNK; i++) {
      if (buf[i] != pattern(tag, off + i)) {
        Serial.printf("read: mismatch at %lu\r\n", (unsigned long)(off + i));
        return;
      }
    }
  }
  Serial.printf("read: block %lu tag %08lX ok\r\n", (unsigned long)block, (unsigned long)tag);
}

static void run(const char *cmd) {
  if (strcmp(cmd, "info") == 0) {
    cmd_info();
  } else if (!dev_ok && (strcmp(cmd, "write") == 0 || strcmp(cmd, "read") == 0 || strcmp(cmd, "wipe") == 0)) {
    Serial.println("store: none");
  } else if (strcmp(cmd, "write") == 0) {
    cmd_write();
  } else if (strcmp(cmd, "read") == 0) {
    cmd_read();
  } else if (strcmp(cmd, "wipe") == 0) {
    unsigned long t = millis();
    int32_t r = mk_blockdev_wipe();
    Serial.printf("wipe: %s in %lu ms\r\n", r == 0 ? "done" : "failed", millis() - t);
  } else if (cmd[0] != 0) {
    Serial.println("commands: info, write, read, wipe");
  }
}

void setup() {
  Serial.begin(115200);
  delay(1000);
  board.begin();  // power rails, such as the T-Beam Supreme's SD rail
  char why[96];
  dev_ok = mk_blockdev_open(&dev, why, sizeof why);
  Serial.println("Meshkeep store self-test");
  if (!dev_ok) Serial.printf("store: %s\r\n", why);
  cmd_info();
}

void loop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (line_len > 0) {
        Serial.println();
        line[line_len] = 0;
        run(line);
        line_len = 0;
      }
    } else if (line_len < sizeof line - 1) {
      line[line_len++] = c;
      Serial.print(c);
    }
  }
  board.loop();
}
