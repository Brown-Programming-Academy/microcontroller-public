// =====================================================================
// Exercise 5 - Voltage meter with a command console (ESP32-S3) - SOLUTION
// ---------------------------------------------------------------------
// Hardware:
//   1 potentiometer - outer legs to 3V3 and GND, middle leg (wiper) -> GPIO1
//                     so the pin sees a voltage between 0V and 3.3V
//   3 LEDs          - each one: GPIO -> 220 ohm resistor -> LED -> GND
//
// Behavior:
//   - The pot voltage is read with the ADC (12 bit: 0..4095) and shown as a
//     level meter on the 3 LEDs (0..3 LEDs on). The LEDs are updated all
//     the time, also while the user is typing.
//   - Text commands arrive over the Serial port (UART, 115200 8N1), one
//     command per line:
//       help          - list the commands
//       read          - print one reading:  raw=2100  mV=1692  level=2
//       stream <ms>   - print a reading every <ms> ms (stream 0 = stop)
//       avg <n>       - average n ADC samples per reading (1..64)
//
// Nothing in loop() blocks: no delay(), no readStringUntil(). Each pass
// reads whatever bytes have arrived, then does whatever is due by millis().
// =====================================================================

#include <Arduino.h>

// ---------- pin assignment ----------
#define POT_PIN 1  // ADC1_CH0 (ADC1 = GPIO1..10; ADC2 is used by WiFi)
#define LED0_PIN 4 // on when level >= 1
#define LED1_PIN 5 // on when level >= 2
#define LED2_PIN 6 // on when level >= 3

// ---------- settings ----------
#define NUM_LEDS 3
#define ADC_MAX 4095   // 12 bit ADC -> 0..4095
#define VREF_MV 3300   // full scale voltage (approximately)
#define AVG_MAX 64     // 64 * 4095 still fits easily in a long
#define LINE_MAX 32    // longest command line we accept (incl. '\0')

static const int LEDS[NUM_LEDS] = {LED0_PIN, LED1_PIN, LED2_PIN};

// ---------- state (changed by the commands) ----------
static int avgSamples = 16;     // samples per reading
static uint32_t streamMs = 0;   // 0 = streaming off
static uint32_t lastPrint = 0;  // millis() of the last streamed reading

// =====================================================================
// Step 1 + 2: ADC
// =====================================================================

// Read the pot n times and return the average.
// A single ADC reading jumps by a few units even at a constant voltage
// (noise); averaging n samples smooths that out.
static int readAvg(int n)
{
    long sum = 0;
    for (int i = 0; i < n; i++)
        sum += analogRead(POT_PIN); // 0..4095
    return sum / n;
}

// raw (0..4095) -> millivolts, by the simple linear formula.
// analogReadMilliVolts(POT_PIN) does the same with the chip's factory
// calibration, which is more accurate (the ADC is not linear near the ends).
static int rawToMv(int raw)
{
    return (long)raw * VREF_MV / ADC_MAX;
}

// raw (0..4095) -> 0..NUM_LEDS. The range is split into 4 equal parts:
// 0..1023 -> 0, 1024..2047 -> 1, 2048..3071 -> 2, 3072..4095 -> 3
static int rawToLevel(int raw)
{
    return raw * (NUM_LEDS + 1) / (ADC_MAX + 1);
}

// LED i is on when the level is above i - a bar graph.
static void showLevel(int level)
{
    for (int i = 0; i < NUM_LEDS; i++)
        digitalWrite(LEDS[i], i < level ? HIGH : LOW);
}

static void printReading(int raw)
{
    Serial.printf("raw=%d  mV=%d  level=%d\n", raw, rawToMv(raw), rawToLevel(raw));
}

// =====================================================================
// Step 3: receive a line over UART without blocking
// =====================================================================

static char line[LINE_MAX];
static int lineLen = 0;

// Takes the bytes that are waiting in the UART receive buffer.
// Returns true when a full line is ready in 'line' (without the '\n').
// Returns false right away if the line is not complete yet - the rest
// of the bytes will be picked up on the next call.
static bool readLine()
{
    while (Serial.available())
    {
        char c = Serial.read();

        // Terminals end a line with "\n", "\r" or "\r\n" - accept all.
        // An empty line (e.g. the '\n' after a '\r') is ignored.
        if (c == '\n' || c == '\r')
        {
            if (lineLen == 0)
                continue;
            line[lineLen] = '\0';
            lineLen = 0;
            return true;
        }

        // Keep room for the '\0'. Extra characters are dropped, so a very
        // long line can never write past the end of the array.
        if (lineLen < LINE_MAX - 1)
            line[lineLen++] = c;
    }
    return false;
}

// =====================================================================
// Step 4: the commands
// =====================================================================

static void printHelp()
{
    Serial.println("commands:");
    Serial.println("  help         this list");
    Serial.println("  read         print one reading");
    Serial.println("  stream <ms>  print every <ms> ms (0 = off)");
    Serial.println("  avg <n>      samples per reading (1..64)");
}

// Parses "<name> <number>". Returns true if cmd starts with name followed
// by a space and a number, and stores the number in *value.
// e.g. parseArg("stream 500", "stream", &v) -> true, v = 500
static bool parseArg(const char *cmd, const char *name, int *value)
{
    int n = strlen(name);
    if (strncmp(cmd, name, n) != 0 || cmd[n] != ' ')
        return false;
    // %d skips leading spaces and must find a number, else sscanf returns 0
    return sscanf(cmd + n, "%d", value) == 1;
}

static void handleCommand(const char *cmd)
{
    int v;

    Serial.printf("> %s\n", cmd); // echo, so the log shows what was typed

    if (strcmp(cmd, "help") == 0)
    {
        printHelp();
    }
    else if (strcmp(cmd, "read") == 0)
    {
        printReading(readAvg(avgSamples));
    }
    else if (parseArg(cmd, "stream", &v))
    {
        if (v < 0)
        {
            Serial.println("ERR stream needs ms >= 0");
            return;
        }
        streamMs = v;
        lastPrint = millis();
        if (streamMs)
            Serial.printf("OK stream every %lu ms\n", (unsigned long)streamMs);
        else
            Serial.println("OK stream off");
    }
    else if (parseArg(cmd, "avg", &v))
    {
        if (v < 1 || v > AVG_MAX)
        {
            Serial.printf("ERR avg must be 1..%d\n", AVG_MAX);
            return;
        }
        avgSamples = v;
        Serial.printf("OK avg = %d samples\n", avgSamples);
    }
    else
    {
        Serial.printf("ERR unknown command '%s' (try 'help')\n", cmd);
    }
}

// =====================================================================
// Entry points
// =====================================================================

void setup()
{
    Serial.begin(115200); // UART: 115200 baud, 8 data bits, no parity, 1 stop

    for (int i = 0; i < NUM_LEDS; i++)
        pinMode(LEDS[i], OUTPUT);

    // 12 bit is the default on the ESP32-S3; set it anyway to be explicit.
    // The default attenuation (11dB) lets the pin measure up to ~3.1V.
    analogReadResolution(12);

    Serial.println("ADC console ready - type 'help'");
}

// One pass = handle input + update outputs. No delay() anywhere, so a
// command is answered right away even while streaming.
void loop()
{
    if (readLine())
        handleCommand(line);

    int raw = readAvg(avgSamples);
    showLevel(rawToLevel(raw));

    // millis() - lastPrint stays correct even when millis() wraps around
    // (after ~49 days), because the subtraction is unsigned.
    if (streamMs && millis() - lastPrint >= streamMs)
    {
        lastPrint = millis();
        printReading(raw);
    }
}
