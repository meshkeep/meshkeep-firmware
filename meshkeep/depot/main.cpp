// Meshkeep depot (meshkeep-spec#72): a copy of examples/simple_repeater/main.cpp
// with the depot role added. Every change is marked "Meshkeep:"; keep the
// rest identical to upstream (meshkeep/UPSTREAM.md, taking a release).
#include <Arduino.h>   // needed for PlatformIO
#include <Mesh.h>

#include "DepotMesh.h"  // Meshkeep: MyMesh plus the depot hooks
#include "bench.h"      // Meshkeep: bench images
#include "depot.h"      // Meshkeep
#include "glue.h"       // Meshkeep
#include "manager.h"    // Meshkeep: WiFi access point
#include "server.h"     // Meshkeep: web server and /mk WebSocket

#ifdef ETHERNET_ENABLED
  #define ETHERNET_CLI_BANNER "MeshCore Repeater CLI"
  #include <helpers/nrf52/EthernetCLI.h>
#endif

StdRNG fast_rng;
SimpleMeshTables tables;

DepotMesh the_mesh(board, radio_driver, *new ArduinoMillis(), fast_rng, rtc_clock, tables);  // Meshkeep

void halt() {
  while (1) ;
}

#if !defined(MESHKEEP_BENCH)
#if !defined(LORA_FREQ) || !defined(LORA_BW) || !defined(LORA_SF) || !defined(LORA_CR)
#error "a depot image sets LORA_FREQ, LORA_BW, LORA_SF and LORA_CR (see [meshkeep_depot])"
#endif
#define MK_DEPOT_STR2(x) #x
#define MK_DEPOT_STR(x) MK_DEPOT_STR2(x)
// Meshkeep: in the image so check_radio.py reads the build's radio defaults.
static const char mk_radio_banner[] = "meshkeep: radio default " MK_DEPOT_STR(LORA_FREQ) " MHz, bw " MK_DEPOT_STR(
  LORA_BW) ", sf " MK_DEPOT_STR(LORA_SF) ", cr 4/" MK_DEPOT_STR(LORA_CR);
#endif

static char command[160];
static mk_frame_reader mk_frames;  // Meshkeep: '<' frames beside the CLI
#if defined(NRF52_PLATFORM) || (defined(ARDUINO_USB_MODE) && ARDUINO_USB_MODE == 1 && ARDUINO_USB_CDC_ON_BOOT)
#define MK_USB_LINK 1
static bool mk_link_was;  // Meshkeep: DTR (nRF52) or host connected (ESP32-S3 native USB)
#endif
#ifdef ETHERNET_ENABLED
static char ethernet_command[160];
#endif

// For power saving
unsigned long POWERSAVING_FIRSTSLEEP_SECS = 120; // The first sleep (if enabled) from boot

#if defined(PIN_USER_BTN) && defined(_SEEED_SENSECAP_SOLAR_H_)
static unsigned long userBtnDownAt = 0;
#define USER_BTN_HOLD_OFF_MILLIS 1500
#endif

void setup() {
  Serial.begin(115200);
  delay(1000);

  board.begin();

#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.begin();
#endif

#if defined(MESH_DEBUG) && defined(NRF52_PLATFORM)
  // give some extra time for serial to settle so
  // boot debug messages can be seen on terminal
  delay(5000);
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

  FILESYSTEM* fs;
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  InternalFS.begin();
  fs = &InternalFS;
  IdentityStore store(InternalFS, "");
#elif defined(ESP32)
  SPIFFS.begin(true);
  fs = &SPIFFS;
  IdentityStore store(SPIFFS, "/identity");
#elif defined(RP2040_PLATFORM)
  LittleFS.begin();
  fs = &LittleFS;
  IdentityStore store(LittleFS, "/identity");
  store.begin();
#else
  #error "need to define filesystem"
#endif
  if (!store.load("_main", the_mesh.self_id)) {
    MESH_DEBUG_PRINTLN("Generating new keypair");
    the_mesh.self_id = radio_new_identity();   // create new random identity
    int count = 0;
    while (count < 10 && (the_mesh.self_id.pub_key[0] == 0x00 || the_mesh.self_id.pub_key[0] == 0xFF)) {  // reserved id hashes
      the_mesh.self_id = radio_new_identity(); count++;
    }
    store.save("_main", the_mesh.self_id);
  }

  Serial.print("Repeater ID: ");
  mesh::Utils::printHex(Serial, the_mesh.self_id.pub_key, PUB_KEY_SIZE); Serial.println();

  command[0] = 0;
#ifdef ETHERNET_ENABLED
  ethernet_command[0] = 0;
#endif

  sensors.begin();

  the_mesh.begin(fs);
#if defined(MESHKEEP_BENCH)
  Serial.println(mk_bench_banner);  // Meshkeep: DepotMesh::begin has applied the bench settings
#else
  Serial.println(mk_radio_banner);  // Meshkeep: build radio defaults
#endif

  mk_frame_reset(&mk_frames);                // Meshkeep
  mk_depot_begin(the_mesh.self_id.pub_key);  // Meshkeep
  mkweb_begin(mk_depot_web());               // Meshkeep: web server, on while the access point is

#ifdef DISPLAY_CLASS
  ui_task.begin(the_mesh.getNodePrefs(), FIRMWARE_BUILD_DATE, FIRMWARE_VERSION, "< Repeater >");
#endif

  mkw_begin(MKW_DEPOT, false, mk_depot_wifi_channel, MESHKEEP_HEAP_RESERVE);  // Meshkeep: access point on demand

#ifdef ETHERNET_ENABLED
  ethernet_start_task();
#endif

  // send out initial zero hop Advertisement to the mesh
#if ENABLE_ADVERT_ON_BOOT == 1
  the_mesh.sendSelfAdvertisement(16000, false);
#endif

  board.onBootComplete();
}

void loop() {
#ifdef MK_USB_LINK
  // Meshkeep: the port's link going down ends the provisioning session.
#if defined(NRF52_PLATFORM)
  bool mk_link = Serial.dtr();
#else
  bool mk_link = HWCDC::isConnected();
#endif
  if (mk_link_was && !mk_link) mk_depot_session_end();
  mk_link_was = mk_link;
#endif
  mk_frame_expire(&mk_frames, millis());  // Meshkeep: a stray '<' goes back to the CLI after 1 s

  // Handle Serial CLI
  int len = strlen(command);
  // `command` must stay NUL-terminated within its bounds. If it ever isn't,
  // strlen() above can return >= sizeof(command) and the loop below would then
  // index past the buffer, so clamp defensively.
  if (len >= (int)sizeof(command)) {
    command[0] = 0;
    len = 0;
  }
  while (Serial.available() && len < sizeof(command)-1) {
    char c = Serial.read();
    // Meshkeep: a '<' at the start of a line begins a frame, read without echo.
    int mk_e = mk_frame_byte(&mk_frames, (uint8_t)c, millis(), len == 0);
    if (mk_e == MK_FR_FRAME) mk_depot_frame(mk_frames.frame, mk_frames.len);
    if (mk_e != MK_FR_CLI) continue;
    if (c != '\n') {
      command[len++] = c;
      command[len] = 0;
      Serial.print(c);
    }
    if (c == '\r') break;
  }
  if (len == sizeof(command)-1) {  // buffer full: treat as a completed line
    command[sizeof(command)-2] = '\r';  // place end-of-line marker inside the buffer
    command[sizeof(command)-1] = 0;     // keep the buffer NUL-terminated
  }

  if (len > 0 && command[len - 1] == '\r') {  // received complete line
    Serial.print('\n');
    command[len - 1] = 0;  // replace newline with C string null terminator
    char reply[160];
    reply[0] = 0;
    mk_depot_session_end();  // Meshkeep: a CLI line ends the session on this port
#ifdef ETHERNET_ENABLED
    if (!ethernet_handle_command(command, reply)) {
      the_mesh.handleCommand(0, command, reply);
    }
#else
#if defined(MESHKEEP_BENCH)
    if (mk_bench_refuses(command)) strcpy(reply, MK_BENCH_REFUSED); else  // Meshkeep: bench images keep the bench radio
#endif
    if (!mk_depot_command(command) &&  // Meshkeep: "meshkeep status"
        !mkw_command(command, MKW_LINK_SERIAL, reply, sizeof(reply)))  // Meshkeep: wifi commands
    the_mesh.MyMesh::handleCommand(0, command, reply);  // Meshkeep: MyMesh::, past the remote admin hook. NOTE: there is no sender_timestamp via serial!
#endif
    if (reply[0]) {
      Serial.print("  -> "); Serial.println(reply);
    }

    command[0] = 0;  // reset command buffer
  }

  board.loop();   // let the board feed its watchdog, run periodic housekeeping

#ifdef ETHERNET_ENABLED
  ethernet_loop_maintain();
  if (ethernet_read_line(ethernet_command, sizeof(ethernet_command))) {
    char reply[160];
    reply[0] = 0;
    if (!ethernet_handle_command(ethernet_command, reply)) {
      the_mesh.handleCommand(0, ethernet_command, reply);
    }
    ethernet_send_reply(reply);
    ethernet_command[0] = 0;
  }
#endif

#if defined(PIN_USER_BTN) && defined(_SEEED_SENSECAP_SOLAR_H_) && !defined(DISPLAY_CLASS)
  // Hold the user button to power off the SenseCAP Solar repeater.
  int btnState = digitalRead(PIN_USER_BTN);
  if (btnState == LOW) {
    if (userBtnDownAt == 0) {
      userBtnDownAt = millis();
    } else if ((unsigned long)(millis() - userBtnDownAt) >= USER_BTN_HOLD_OFF_MILLIS) {
      Serial.println("Powering off...");
      board.powerOff();  // does not return
    }
  } else {
    userBtnDownAt = 0;
  }
#endif

  the_mesh.loop();
  mk_depot_loop();        // Meshkeep
  mkw_loop();             // Meshkeep
  mkweb_loop();           // Meshkeep
  the_mesh.feedDepot();   // Meshkeep
  sensors.loop();
#ifdef DISPLAY_CLASS
  if (!mkw_display(&display))  // Meshkeep: SSID, password and address while the access point is on
  ui_task.loop();
#endif
  rtc_clock.tick();

#ifdef HAS_EXTERNAL_WATCHDOG
  external_watchdog.loop();
#endif
  // Meshkeep: power saving stays off in the depot; the core's timers run from the loop.
  if (false && the_mesh.getNodePrefs()->powersaving_enabled && !the_mesh.hasPendingWork()) {
#if defined(NRF52_PLATFORM)
    board.sleep(0); // nrf ignores seconds param, sleeps whenever possible
#else
    if (the_mesh.millisHasNowPassed(POWERSAVING_FIRSTSLEEP_SECS * 1000)) { // To check if it is time to sleep
      board.sleep(30); // Sleep. Wake up after a while or when receiving a LoRa packet
    }
#endif
  }
}
