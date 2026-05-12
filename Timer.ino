#include <Arduino.h>
#include <RTClib.h>
#include <TFT_eSPI.h>
#include "Fonts/Custom/FreeSans14.h"
#include "Fonts/Custom/FreeSans28.h"

#if CONFIG_FREERTOS_UNICORE
#define TASK_RUNNING_CORE 0
#else
#define TASK_RUNNING_CORE 1
#endif

#define LED_PIN 2

// Number of circles to draw
#define CNUMBER 42

// Define the width and height according to the TFT and the
// available memory. The sprites will require:
//     DWIDTH * DHEIGHT * 2 bytes of RAM
// Note: for a 240 * 320 area this is 150 Kbytes!
#define DWIDTH TFT_WIDTH
#define DHEIGHT TFT_HEIGHT

// Library instance
TFT_eSPI tft = TFT_eSPI();

// Create two sprites for a DMA toggle buffer and one for BS"D.
TFT_eSprite spr[3] = { TFT_eSprite(&tft), TFT_eSprite(&tft), TFT_eSprite(&tft) };

const int bsdFrameWidth = 36;
const int bsdFrameHeight = 16;

// Backlight exponential fade config
const int fadeSteps = 100;
float R;
int brightness = fadeSteps;
int nextBrightness = fadeSteps;
SemaphoreHandle_t brightnessMutex;

// Pointers to start of Sprites in RAM (these are then "image" pointers)
// 0: top half of the screen
// 1: bottom half of the screen
// 2: BS"D
uint16_t *sprPtr[3];

// Define tasks
void TaskBlink(void *pvParameters);
void TaskAnalogRead(void *pvParameters);

// #########################################################################
// Setup
// #########################################################################
void setup() {
  // Initialize serial communication at 115200 bits per second:
  Serial.begin(115200);
  Serial.println("Timer is booting...");

  setupTFT();
  setupTasks();
  // Now the task scheduler, which takes over control
  // of scheduling individual tasks, is automatically started.
}

// void drawRTL(TFT_eSprite spr, char * s, x int, y int) {

// }

void setupTFT() {
  Serial.println("Initializing the display...");
  tft.init();
  tft.initDMA();

  // Configure backlight exponential fade
  Serial.println("> Setting up backlight PWM...");
  R = (fadeSteps * log10(2)) / log10(255);
  brightnessMutex = xSemaphoreCreateMutex();
  const int ledPin = TFT_BL;
  const int freq = 5000;
  const int resolution = 8;
  ledcAttach(ledPin, freq, resolution);

  // Create 2 sprites, each is half the size of the screen
  Serial.println("> Setting up display buffers and sprites...");
  sprPtr[0] = (uint16_t *)spr[0].createSprite(DWIDTH, DHEIGHT / 2);
  sprPtr[1] = (uint16_t *)spr[1].createSprite(DWIDTH, DHEIGHT / 2);
  // Static sprite for BS"D
  sprPtr[2] = (uint16_t *)spr[2].createSprite(bsdFrameWidth, bsdFrameHeight);

  // Move the sprite 1 coordinate datum upwards half the screen height
  // so from coordinate point of view it occupies the bottom of screen
  spr[1].setViewport(0, -DHEIGHT / 2, DWIDTH, DHEIGHT);

  // Define text datum for each Sprite
  for (int sel = 0; sel < 3; sel++) {
    spr[sel].setTextDatum(sel == 2 ? TR_DATUM : TL_DATUM);
    spr[sel].setAttribute(UTF8_SWITCH, true);
    spr[sel].loadFont(sel == 2 ? FreeSans14 : FreeSans28);
  }

  // Prep the BS"D sprite
  uint16_t bg = TFT_WHITE;
  spr[2].fillSprite(bg);
  spr[2].setTextColor(TFT_BLACK, bg);
  const char bsd[16] = "ד”סב"; // Pre-reversed, since renderer can't RTL
  // int bsdWidth = spr[sel].textWidth(bsd);
  spr[2].drawString(bsd, bsdFrameWidth-2, 1);
  spr[2].unloadFont();

  tft.startWrite();  // TFT chip select held low permanently
  Serial.println("Display ready to draw.");
}

void setupTasks() {
  Serial.println("Starting tasks...");
  // Set up tasks to run independently.
  uint32_t blink_delay = 1000;  // Delay between changing state on LED pin
  xTaskCreate(
    TaskBlink,
    "Task Blink",  // A name just for humans
    2048,          // The stack size can be checked by calling `uxHighWaterMark = uxTaskGetStackHighWaterMark(NULL);`
    NULL,          // When no parameter is used, simply pass NULL
    2,             // Priority
    NULL           // Task handle is not used here - simply pass NULL
  );

  // This variant of task creation can also specify on which core it will be run (only relevant for multi-core ESPs)
  xTaskCreatePinnedToCore(
    TaskTFT,
    "TFT Driver",
    2048,              // Stack size
    NULL,              // When no parameter is used, simply pass NULL
    1,                 // Priority
    NULL,              // Task handle is not used here - simply pass NULL
    TASK_RUNNING_CORE  // Core on which the task will run
  );
}

void loop() { /* nothing here - see tasks */
}

// #########################################################################
// Render circles to sprite 0 or 1 and initiate DMA
// #########################################################################
void drawUpdate(bool sel) {
  static int last = 0;
  static int next = 0;
  const uint16_t bg = TFT_WHITE;
  spr[sel].fillSprite(bg);

  spr[sel].pushImage(DWIDTH-bsdFrameWidth, 0, bsdFrameWidth, bsdFrameHeight, sprPtr[2]);

  spr[sel].setTextColor(TFT_BLACK, bg);

  int cpad = spr[sel].textWidth("100");
  int apad = spr[sel].textWidth(" → ");
  spr[sel].setTextPadding(cpad);
  spr[sel].drawNumber(last, 1, 1);
  spr[sel].drawString(" → ", 1+cpad, 1);
  spr[sel].drawNumber(next, 1+cpad+apad, 1);

  tft.pushImageDMA(0, sel * DHEIGHT / 2, DWIDTH, DHEIGHT / 2, sprPtr[sel]);

  // Update widgets after bottom half has been drawn
  if (sel) {
    if (xSemaphoreTake(brightnessMutex, portMAX_DELAY)) {
      last = brightness;
      next = nextBrightness;
      xSemaphoreGive(brightnessMutex);
    }
  }
}

int signOfDelta(int a, int b) {
  int raw = b - a;
  if (raw == 0) {
    return 0;
  } else if (raw < 0) {
    return -1;
  } else {
    return 1;
  }
}

/*--------------------------------------------------*/
/*---------------------- Tasks ---------------------*/
/*--------------------------------------------------*/

void TaskBlink(void *pvParameters) {
  (void)pvParameters;

  for (;;) {
    int current = 0;
    int dir = 0;
    if (xSemaphoreTake(brightnessMutex, portMAX_DELAY)) {
      if (brightness == nextBrightness) {
        // Reached our setpoint; set the opposite
        nextBrightness = nextBrightness == 0 ? fadeSteps : 0;
      }
      dir = signOfDelta(brightness, nextBrightness);
      brightness += dir;
      current = brightness;
      xSemaphoreGive(brightnessMutex);
    }
    if (dir != 0) {
      // Change the PWM by one step to current.
      int dutyCycle = pow(2, (current / R)) - 1;
      ledcWrite(TFT_BL, dutyCycle);
    }
    delay(10);
  }
}

void TaskTFT(void *pvParameters) {
  (void)pvParameters;
  for (;;) {
    drawUpdate(0);  // Update top half
    drawUpdate(1);  // Update bottom half
  }
}