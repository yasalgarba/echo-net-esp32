/*
  ECHO-Net ButtonTest  -  for the FIELD board (ESP32-S3 CAM). No radio, nothing else: it only checks buttons and LEDs.

  Wiring (same as ECHO_Field):  buttons to GND: RED = GPIO1, YELLOW = GPIO2, GREEN = GPIO14
                                LEDs (each through 220 ohm to GND): red = GPIO41, yellow = GPIO42, green = GPIO47
  Open the Serial Monitor at 115200 baud.

  1) LED TEST at start-up: red, yellow and green blink 3 times each, one colour at a time.
     A colour that never lights = a wiring problem on THAT LED (see the hints printed below).
  2) BUTTON TEST: every press is reported as a group of edges, for example
        PRESS YELLOW: 2 edges in 0.4 ms, settled at level 0 -> clean
     - clean press: 1-6 edges, settles in under 5 ms
     - weak or floating ground: many edges, or it takes more than 20 ms to settle, or a long time before the first edge
  3) Keys in the Serial Monitor:  1 / 2 / 3 = switch the red / yellow / green LED on or off,  s = print pin levels now.
  If a button does not print anything when you press it, the button wiring is wrong (not the radio, not the firmware).
*/
#define PIN_BTN_RED     1
#define PIN_BTN_YELLOW  2
#define PIN_BTN_GREEN   14
#define PIN_LED_RED     41
#define PIN_LED_YELLOW  42
#define PIN_LED_GREEN   47

struct Btn {
  uint8_t pin;
  const char *name;
  int level;               // last level seen
  uint32_t firstEdgeUs;    // start of the current group of edges
  uint32_t lastEdgeUs;
  uint16_t edges;
  bool open;               // a group of edges is being collected
};
Btn btn[3] = {
  {PIN_BTN_RED, "RED", HIGH, 0, 0, 0, false},
  {PIN_BTN_YELLOW, "YELLOW", HIGH, 0, 0, 0, false},
  {PIN_BTN_GREEN, "GREEN", HIGH, 0, 0, 0, false}
};
const uint8_t ledPin[3] = {PIN_LED_RED, PIN_LED_YELLOW, PIN_LED_GREEN};
const char *ledName[3] = {"RED", "YELLOW", "GREEN"};
bool ledOn[3] = {false, false, false};
uint32_t lastPrint = 0;

void ledTest() {
  Serial.println("LED TEST: each colour blinks 3 times. Watch the LEDs.");
  for (int i = 0; i < 3; i++) {
    Serial.printf("  %s LED on GPIO%d ...\n", ledName[i], ledPin[i]);
    for (int k = 0; k < 3; k++) { digitalWrite(ledPin[i], HIGH); delay(180); digitalWrite(ledPin[i], LOW); delay(180); }
  }
  Serial.println("If a colour did not light: check (1) the LED's long leg goes to the resistor / GPIO side, short leg to GND,");
  Serial.println("(2) the resistor is really in the line, (3) the ground wire of that LED, (4) swap in another LED (it may be damaged).");
}

void report(Btn &b) {
  uint32_t span = b.lastEdgeUs - b.firstEdgeUs;
  const char *verdict = (b.edges <= 6 && span < 5000) ? "clean" : (span < 20000 ? "a little noisy" : "NOISY / weak or floating ground?");
  Serial.printf("PRESS %-6s: %u edges in %.1f ms, settled at level %d -> %s\n", b.name, (unsigned)b.edges, span / 1000.0, b.level, verdict);
  b.open = false;
  b.edges = 0;
}

void printLevels() {
  Serial.printf("LEVELS  RED(GPIO%d)=%d  YELLOW(GPIO%d)=%d  GREEN(GPIO%d)=%d   (1 = released, 0 = pressed)\n",
                PIN_BTN_RED, digitalRead(PIN_BTN_RED), PIN_BTN_YELLOW, digitalRead(PIN_BTN_YELLOW), PIN_BTN_GREEN, digitalRead(PIN_BTN_GREEN));
}

void setup() {
  Serial.begin(115200);
  delay(500);
  for (int i = 0; i < 3; i++) { pinMode(btn[i].pin, INPUT_PULLUP); pinMode(ledPin[i], OUTPUT); digitalWrite(ledPin[i], LOW); }
  Serial.println("\n# ECHO-Net ButtonTest (field board, ESP32-S3)");
  ledTest();
  Serial.println("BUTTON TEST: press each button. Keys: 1/2/3 toggle LEDs, s = show levels.");
  printLevels();
}

void loop() {
  uint32_t nowUs = micros();
  for (int i = 0; i < 3; i++) {
    Btn &b = btn[i];
    int v = digitalRead(b.pin);
    if (v != b.level) {
      if (!b.open) { b.open = true; b.firstEdgeUs = nowUs; b.edges = 0; }
      b.edges++;
      b.lastEdgeUs = nowUs;
      b.level = v;
    }
    if (b.open && (uint32_t)(nowUs - b.lastEdgeUs) > 300000UL) report(b);      // no change for 300 ms: group finished
  }
  while (Serial.available()) {
    char c = Serial.read();
    if (c >= '1' && c <= '3') { int i = c - '1'; ledOn[i] = !ledOn[i]; digitalWrite(ledPin[i], ledOn[i]); Serial.printf("%s LED %s\n", ledName[i], ledOn[i] ? "ON" : "off"); }
    if (c == 's') printLevels();
  }
  if (millis() - lastPrint > 5000) { lastPrint = millis(); printLevels(); }
}
