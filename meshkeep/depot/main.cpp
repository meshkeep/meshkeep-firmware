// Depot firmware main: examples/simple_repeater/main.cpp with the depot role
// added (meshkeep-spec#72). Repeater behaviour, settings and CLI are
// upstream's, from examples/simple_repeater/MyMesh.cpp. Differences:
//
// - DepotMesh feeds received packets to the core and queues its packets.
// - The serial loop also reads Meshkeep frames: a '<' as the first byte of a
//   line starts one (wire format section 8). A CLI line, or on nRF52 a DTR
//   drop, ends the provisioning session.
// - "meshkeep status" is answered here.
// - No power saving: the core's timers run from the loop.
// - No Ethernet CLI.
#include <Arduino.h>  // needed for PlatformIO
#include <Mesh.h>

#include "DepotMesh.h"
#include "depot.h"
#include "glue.h"

StdRNG fast_rng;
SimpleMeshTables tables;

DepotMesh the_mesh(board, radio_driver, *new ArduinoMillis(), fast_rng, rtc_clock, tables);

void halt() {
  while (1);
}

static char command[160];
static mk_frame_reader frames;
#if defined(NRF52_PLATFORM)
static bool dtr_was;
#endif

void setup() {
  Serial.begin(115200);
  delay(1000);

  board.begin();

#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.begin();
#endif

#ifdef DISPLAY_CLASS
  if (display.begin()) {
    display.startFrame();
    display.setCursor(0, 0);
    display.print("Please wait...");
    display.endFrame();
  }
#endif

  if (!radio_init()) {
    MESH_DEBUG_PRINTLN("Radio init failed!");
    halt();
  }

  fast_rng.begin(radio_driver.getRngSeed());

  FILESYSTEM *fs;
#if defined(NRF52_PLATFORM)
  InternalFS.begin();
  fs = &InternalFS;
  IdentityStore store(InternalFS, "");
#elif defined(ESP32)
  SPIFFS.begin(true);
  fs = &SPIFFS;
  IdentityStore store(SPIFFS, "/identity");
#else
#error "Meshkeep depot: ESP32 and nRF52 only"
#endif
  if (!store.load("_main", the_mesh.self_id)) {
    MESH_DEBUG_PRINTLN("Generating new keypair");
    the_mesh.self_id = radio_new_identity();  // create new random identity
    int count = 0;
    while (count < 10 && (the_mesh.self_id.pub_key[0] == 0x00 || the_mesh.self_id.pub_key[0] == 0xFF)) {  // reserved id hashes
      the_mesh.self_id = radio_new_identity();
      count++;
    }
    store.save("_main", the_mesh.self_id);
  }

  Serial.print("Repeater ID: ");
  mesh::Utils::printHex(Serial, the_mesh.self_id.pub_key, PUB_KEY_SIZE);
  Serial.println();

  command[0] = 0;
  mk_frame_reset(&frames);

  sensors.begin();

  the_mesh.begin(fs);

  mk_depot_begin(the_mesh.self_id.pub_key);

#ifdef DISPLAY_CLASS
  ui_task.begin(the_mesh.getNodePrefs(), FIRMWARE_BUILD_DATE, FIRMWARE_VERSION, "< Depot >");
#endif

  // The repeater's own zero-hop advert, as upstream. The depot role sends none.
#if ENABLE_ADVERT_ON_BOOT == 1
  the_mesh.sendSelfAdvertisement(16000, false);
#endif

  board.onBootComplete();
}

static void run_line() {
  Serial.print('\n');
  mk_depot_session_end();  // a CLI line ends the Meshkeep session on this port
  if (mk_depot_command(command)) return;
  char reply[160];
  reply[0] = 0;
  the_mesh.handleCommand(0, command, reply);  // NOTE: there is no sender_timestamp via serial!
  if (reply[0]) {
    Serial.print("  -> ");
    Serial.println(reply);
  }
}

static void serial_loop() {
#if defined(NRF52_PLATFORM)
  bool dtr = Serial.dtr();
  if (dtr_was && !dtr) mk_depot_session_end();
  dtr_was = dtr;
#endif
  mk_frame_expire(&frames, millis());  // a stray '<' goes back to the CLI after 1 s
  int len = strlen(command);
  while (Serial.available() && len < (int)sizeof(command) - 1) {
    char c = Serial.read();
    int e = mk_frame_byte(&frames, (uint8_t)c, millis(), len == 0);
    if (e == MK_FR_FRAME) {
      mk_depot_frame(frames.frame, frames.len);
      continue;
    }
    if (e != MK_FR_CLI) continue;
    if (c != '\n') {
      command[len++] = c;
      command[len] = 0;
      Serial.print(c);
    }
    if (c == '\r') break;
  }
  if (len == sizeof(command) - 1) {  // buffer full: treat as a completed line
    command[sizeof(command) - 2] = '\r';
    command[sizeof(command) - 1] = 0;
  }
  if (len > 0 && command[len - 1] == '\r') {  // received complete line
    command[len - 1] = 0;
    run_line();
    command[0] = 0;
  }
}

void loop() {
  serial_loop();

  board.loop();  // let the board feed its watchdog, run periodic housekeeping

  the_mesh.loop();
  mk_depot_loop();
  the_mesh.feedDepot();
  sensors.loop();
#ifdef DISPLAY_CLASS
  ui_task.loop();
#endif
  rtc_clock.tick();

#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.loop();
#endif
}
