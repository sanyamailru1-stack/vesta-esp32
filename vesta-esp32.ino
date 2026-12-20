#include <Wire.h>
#include "driver/twai.h"
#include "esp_sleep.h"

#define CAN_TX_PIN GPIO_NUM_5
#define CAN_RX_PIN GPIO_NUM_4
#define OLED_SDA   21
#define OLED_SCL   22
#define OLED_ADDR  0x3C

// Разрешение экрана: 64 и 32 для OLED 0.49" (поменяйте на 128 и 64 для OLED 0.96")
#define SCREEN_WIDTH  64
#define SCREEN_HEIGHT 32

#define TEMP_DURATION   50000UL  // 50 секунд показываем температуру
#define FUEL_DURATION   10000UL  // 10 секунд показываем топливо (цикл 60 сек)
#define SLEEP_TIMEOUT   3000UL   // Уход в сон через 3 сек после выключения зажигания
#define WAKE_CHECK_SEC  1        // Проверка зажигания во сне каждые 1 сек

unsigned long lastRequest = 0;
unsigned long lastResponse = 0;
unsigned long stateTimer = 0;

int engineTemp = -99;
int fuelLiters = -1;
bool showFuelScreen = false;

// Встроенный шрифт 5x7 (цифры 0-9, '-', 'o', 'L', пробел)
const uint8_t font5x7[][5] = {
  {0x3E, 0x51, 0x49, 0x45, 0x3E}, // 0
  {0x00, 0x42, 0x7F, 0x40, 0x00}, // 1
  {0x42, 0x61, 0x51, 0x49, 0x46}, // 2
  {0x21, 0x41, 0x45, 0x4B, 0x31}, // 3
  {0x18, 0x14, 0x12, 0x7F, 0x10}, // 4
  {0x27, 0x45, 0x45, 0x45, 0x39}, // 5
  {0x3C, 0x4A, 0x49, 0x49, 0x30}, // 6
  {0x01, 0x71, 0x09, 0x05, 0x03}, // 7
  {0x36, 0x49, 0x49, 0x49, 0x36}, // 8
  {0x06, 0x49, 0x49, 0x29, 0x1E}, // 9
  {0x08, 0x08, 0x08, 0x08, 0x08}, // - (10)
  {0x06, 0x09, 0x09, 0x06, 0x00}, // o (11)
  {0x7F, 0x40, 0x40, 0x40, 0x40}, // L (12)
  {0x00, 0x00, 0x00, 0x00, 0x00}  // пробел (13)
};

uint8_t buffer[SCREEN_WIDTH * (SCREEN_HEIGHT / 8)];

void oledCmd(uint8_t c) {
  Wire.beginTransmission(OLED_ADDR);
  Wire.write(0x00);
  Wire.write(c);
  Wire.endTransmission();
}

void oledInit() {
  oledCmd(0xAE);
  oledCmd(0xD5); oledCmd(0x80);
  oledCmd(0xA8); oledCmd(SCREEN_HEIGHT - 1);
  oledCmd(0xD3); oledCmd(0x00);
  oledCmd(0x40);
  oledCmd(0x8D); oledCmd(0x14);
  oledCmd(0x20); oledCmd(0x00);
  oledCmd(0xA1);
  oledCmd(0xC8);
  oledCmd(0xDA); oledCmd(SCREEN_HEIGHT == 32 ? 0x02 : 0x12);
  oledCmd(0x81); oledCmd(0xCF);
  oledCmd(0xD9); oledCmd(0xF1);
  oledCmd(0xDB); oledCmd(0x40);
  oledCmd(0xA4);
  oledCmd(0xA6);
  oledCmd(0xAF);
}

void oledDisplay() {
  oledCmd(0x21); oledCmd(0); oledCmd(SCREEN_WIDTH - 1);
  oledCmd(0x22); oledCmd(0); oledCmd((SCREEN_HEIGHT / 8) - 1);
  for (uint16_t i = 0; i < sizeof(buffer); i += 16) {
    Wire.beginTransmission(OLED_ADDR);
    Wire.write(0x40);
    for (uint8_t j = 0; j < 16 && (i + j) < sizeof(buffer); j++) {
      Wire.write(buffer[i + j]);
    }
    Wire.endTransmission();
  }
}

void drawPixel(int x, int y) {
  if (x < 0 || x >= SCREEN_WIDTH || y < 0 || y >= SCREEN_HEIGHT) return;
  buffer[x + (y / 8) * SCREEN_WIDTH] |= (1 << (y & 7));
}

void drawCharBig(int x, int y, int idx, int scale) {
  for (int col = 0; col < 5; col++) {
    uint8_t line = font5x7[idx][col];
    for (int row = 0; row < 7; row++) {
      if (line & (1 << row)) {
        for (int dx = 0; dx < scale; dx++)
          for (int dy = 0; dy < scale; dy++)
            drawPixel(x + col * scale + dx, y + row * scale + dy);
      }
    }
  }
}

void drawNumber(int val, bool isFuel) {
  memset(buffer, 0, sizeof(buffer));
  int scale = (SCREEN_HEIGHT == 32) ? 3 : 5;
  int x = 2;
  int y = (SCREEN_HEIGHT - 7 * scale) / 2;

  if (val < 0) {
    drawCharBig(x, y, 10, scale);
    x += 6 * scale;
    val = -val;
  }
  if (val >= 100) {
    drawCharBig(x, y, (val / 100) % 10, scale);
    x += 6 * scale;
  }
  if (val >= 10 || val >= 100) {
    drawCharBig(x, y, (val / 10) % 10, scale);
    x += 6 * scale;
  }
  drawCharBig(x, y, val % 10, scale);
  x += 6 * scale;

  if (isFuel) {
    drawCharBig(x + 2, y + scale, 12, scale - 1); // 'L'
  } else {
    drawCharBig(x + 1, y, 11, scale - 1);         // 'o'
  }
  oledDisplay();
}

void goToDeepSleep() {
  memset(buffer, 0, sizeof(buffer));
  oledDisplay();
  oledCmd(0xAE); // Выключить OLED
  twai_stop();
  twai_driver_uninstall();
  esp_sleep_enable_timer_wakeup(WAKE_CHECK_SEC * 1000000ULL);
  esp_deep_sleep_start();
}

void setup() {
  Serial.begin(115200);
  Wire.begin(OLED_SDA, OLED_SCL);
  oledInit();

  bool wokeFromSleep = (esp_sleep_get_wakeup_cause() == ESP_SLEEP_WAKEUP_TIMER);

  twai_general_config_t g_config = TWAI_GENERAL_CONFIG_DEFAULT(CAN_TX_PIN, CAN_RX_PIN, TWAI_MODE_NORMAL);
  twai_timing_config_t  t_config = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t  f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

  if (twai_driver_install(&g_config, &t_config, &f_config) == ESP_OK) {
    twai_start();
  }

  if (wokeFromSleep) {
    twai_message_t txMsg = {};
    txMsg.identifier = 0x7E0;
    txMsg.data_length_code = 8;
    txMsg.data[0] = 0x02; txMsg.data[1] = 0x01; txMsg.data[2] = 0x05;
    twai_transmit(&txMsg, pdMS_TO_TICKS(10));

    unsigned long checkStart = millis();
    bool ignitionOn = false;
    while (millis() - checkStart < 40) {
      twai_message_t rxMsg;
      if (twai_receive(&rxMsg, pdMS_TO_TICKS(5)) == ESP_OK) {
        if (rxMsg.identifier == 0x7E8 && rxMsg.data[1] == 0x41 && rxMsg.data[2] == 0x05) {
          engineTemp = (int)rxMsg.data[3] - 40;
          ignitionOn = true;
          break;
        }
      }
    }
    if (!ignitionOn) {
      twai_stop();
      twai_driver_uninstall();
      esp_sleep_enable_timer_wakeup(WAKE_CHECK_SEC * 1000000ULL);
      esp_deep_sleep_start();
    } else {
      oledCmd(0xAF);
    }
  }

  lastResponse = millis();
  stateTimer = millis();
}

void loop() {
  unsigned long now = millis();

  if (now - lastRequest >= 500) {
    lastRequest = now;
    twai_message_t txMsg = {};
    txMsg.identifier = 0x7E0;
    txMsg.data_length_code = 8;
    txMsg.data[0] = 0x02; txMsg.data[1] = 0x01; txMsg.data[2] = 0x05;
    twai_transmit(&txMsg, pdMS_TO_TICKS(10));
  }

  twai_message_t rxMsg;
  while (twai_receive(&rxMsg, 0) == ESP_OK) {
    if (rxMsg.identifier == 0x7E8 && rxMsg.data[1] == 0x41 && rxMsg.data[2] == 0x05) {
      lastResponse = millis();
      engineTemp = (int)rxMsg.data[3] - 40;
    }
    if (rxMsg.identifier == 0x551 && rxMsg.data_length_code >= 6) {
      if (rxMsg.data[5] <= 60) {
        fuelLiters = rxMsg.data[5];
      }
    }
  }

  if (millis() - lastResponse > SLEEP_TIMEOUT) {
    goToDeepSleep();
  }

  if (!showFuelScreen) {
    if (now - stateTimer >= TEMP_DURATION) {
      stateTimer = now;
      if (fuelLiters >= 0) showFuelScreen = true;
    }
  } else {
    if (now - stateTimer >= FUEL_DURATION) {
      stateTimer = now;
      showFuelScreen = false;
    }
  }

  if (!showFuelScreen) {
    drawNumber(engineTemp, false);
  } else {
    drawNumber(fuelLiters, true);
  }
  delay(100);
}
