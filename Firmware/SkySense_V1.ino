/*
  SkySense V1 - open starter firmware
  ESP32-C3-MINI-1-N4 + BMP280 + ICM-42688-P + WS2812B-1313-V6
  Requires Arduino-ESP32 core 3.x, Adafruit NeoPixel library.
  Board powered by regulated 5V through JST; USB-C is data-only.
  UART output is custom CSV, NOT a flight-controller protocol.
  Check pin assignments against the final PCB/netlist before uploading.
*/
#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_NeoPixel.h>
#include <math.h>

// --- SkySense V1 PCB GPIO assignments ---
constexpr int PIN_SDA = 4;
constexpr int PIN_SCL = 5;
constexpr int PIN_LED = 10;
constexpr int PIN_UART_TX = 21;
constexpr int PIN_UART_RX = 20;
constexpr int PIN_IMU_INT = 6; // optional; not used in this polling example

constexpr uint32_t USB_BAUD = 115200;
constexpr uint32_t FC_BAUD = 115200;
constexpr uint32_t SAMPLE_PERIOD_MS = 100; // 10 Hz
constexpr float SEA_LEVEL_HPA = 1013.25f; // adjust for local conditions

constexpr uint8_t BMP_ADDR = 0x76; // SDO tied to GND
constexpr uint8_t IMU_ADDR = 0x68; // AD0 tied to GND

HardwareSerial FlightSerial(1);
Adafruit_NeoPixel statusLED(1, PIN_LED, NEO_GRB + NEO_KHZ800);

bool bmpReady = false;
bool imuReady = false;
uint32_t lastSample = 0;

bool readRegs(uint8_t addr, uint8_t reg, uint8_t *dest, size_t n) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom(addr, n, true) != n) return false;
  for (size_t i = 0; i < n; ++i) dest[i] = Wire.read();
  return true;
}
bool writeReg(uint8_t addr, uint8_t reg, uint8_t value) {
  Wire.beginTransmission(addr);
  Wire.write(reg);
  Wire.write(value);
  return Wire.endTransmission() == 0;
}
uint16_t u16le(const uint8_t *p) { return uint16_t(p[0]) | (uint16_t(p[1]) << 8); }
int16_t s16be(const uint8_t *p) { return int16_t((uint16_t(p[0]) << 8) | p[1]); }

// BMP280 calibration coefficients (Bosch compensation algorithm)
uint16_t dig_T1, dig_P1;
int16_t dig_T2, dig_T3, dig_P2, dig_P3, dig_P4, dig_P5, dig_P6, dig_P7, dig_P8, dig_P9;
int32_t tFine;

bool beginBMP() {
  uint8_t id;
  if (!readRegs(BMP_ADDR, 0xD0, &id, 1) || id != 0x58) return false;
  uint8_t c[24];
  if (!readRegs(BMP_ADDR, 0x88, c, sizeof(c))) return false;
  dig_T1 = u16le(c); dig_T2 = (int16_t)u16le(c+2); dig_T3 = (int16_t)u16le(c+4);
  dig_P1 = u16le(c+6); dig_P2 = (int16_t)u16le(c+8); dig_P3 = (int16_t)u16le(c+10);
  dig_P4 = (int16_t)u16le(c+12); dig_P5 = (int16_t)u16le(c+14);
  dig_P6 = (int16_t)u16le(c+16); dig_P7 = (int16_t)u16le(c+18);
  dig_P8 = (int16_t)u16le(c+20); dig_P9 = (int16_t)u16le(c+22);
  if (!dig_P1) return false;
  // normal mode, temperature x2, pressure x16
  return writeReg(BMP_ADDR, 0xF5, 0x10) && writeReg(BMP_ADDR, 0xF4, 0x57);
}

bool readBMP(float &tempC, float &pressureHpa, float &altM) {
  uint8_t b[6];
  if (!readRegs(BMP_ADDR, 0xF7, b, 6)) return false;
  int32_t adcP = (int32_t(b[0]) << 12) | (int32_t(b[1]) << 4) | (b[2] >> 4);
  int32_t adcT = (int32_t(b[3]) << 12) | (int32_t(b[4]) << 4) | (b[5] >> 4);
  if (adcP == 0x80000 || adcT == 0x80000) return false;
  int32_t v1 = ((((adcT >> 3) - (int32_t(dig_T1) << 1))) * int32_t(dig_T2)) >> 11;
  int32_t v2 = (((((adcT >> 4) - int32_t(dig_T1)) * ((adcT >> 4) - int32_t(dig_T1))) >> 12) * int32_t(dig_T3)) >> 14;
  tFine = v1 + v2;
  tempC = float((tFine * 5 + 128) >> 8) / 100.0f;
  // 64-bit pressure compensation from BMP280 datasheet
  int64_t a = int64_t(tFine) - 128000;
  int64_t b2 = a * a * int64_t(dig_P6);
  b2 += (a * int64_t(dig_P5)) << 17;
  b2 += int64_t(dig_P4) << 35;
  a = ((a * a * int64_t(dig_P3)) >> 8) + ((a * int64_t(dig_P2)) << 12);
  a = (((int64_t(1) << 47) + a) * int64_t(dig_P1)) >> 33;
  if (a == 0) return false;
  int64_t p = 1048576 - adcP;
  p = (((p << 31) - b2) * 3125) / a;
  a = (int64_t(dig_P9) * (p >> 13) * (p >> 13)) >> 25;
  b2 = (int64_t(dig_P8) * p) >> 19;
  p = ((p + a + b2) >> 8) + (int64_t(dig_P7) << 4);
  pressureHpa = float(p) / 25600.0f;
  if (pressureHpa <= 0) return false;
  altM = 44330.0f * (1.0f - powf(pressureHpa / SEA_LEVEL_HPA, 0.19029495f));
  return true;
}

bool beginIMU() {
  uint8_t who = 0;
  if (!readRegs(IMU_ADDR, 0x75, &who, 1) || who != 0x47) return false;
  // PWR_MGMT0: gyro low-noise + accel low-noise
  if (!writeReg(IMU_ADDR, 0x4E, 0x0F)) return false;
  delay(50);
  // GYRO_CONFIG0: ±2000 dps, 100 Hz ODR (0x08)
  // ACCEL_CONFIG0: ±16 g, 100 Hz ODR (0x08)
  return writeReg(IMU_ADDR, 0x4F, 0x08) && writeReg(IMU_ADDR, 0x50, 0x08);
}

bool readIMU(float &ax, float &ay, float &az, float &gx, float &gy, float &gz) {
  // Bank 0: ACCEL_DATA_X1 at 0x1F, six accel bytes then six gyro bytes
  uint8_t b[12];
  if (!readRegs(IMU_ADDR, 0x1F, b, sizeof(b))) return false;
  constexpr float ACCEL_SCALE = 2048.0f; // LSB/g at ±16 g
  constexpr float GYRO_SCALE = 16.4f; // LSB/(degrees/s) at ±2000 dps
  ax = s16be(b) / ACCEL_SCALE;
  ay = s16be(b+2) / ACCEL_SCALE;
  az = s16be(b+4) / ACCEL_SCALE;
  gx = s16be(b+6) / GYRO_SCALE;
  gy = s16be(b+8) / GYRO_SCALE;
  gz = s16be(b+10) / GYRO_SCALE;
  return true;
}

void setStatus(uint8_t r, uint8_t g, uint8_t b) {
  statusLED.setPixelColor(0, statusLED.Color(r, g, b));
  statusLED.show();
}

void setup() {
  Serial.begin(USB_BAUD);
  FlightSerial.begin(FC_BAUD, SERIAL_8N1, PIN_UART_RX, PIN_UART_TX);
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(100000);
  statusLED.begin();
  statusLED.setBrightness(20);
  setStatus(0, 0, 20); // blue during initialization
  delay(100);
  bmpReady = beginBMP();
  imuReady = beginIMU();
  Serial.printf("SkySense V1: BMP280=%s, ICM42688=%s\n", bmpReady ? "OK" : "FAIL", imuReady ? "OK" : "FAIL");
  setStatus(bmpReady && imuReady ? 0 : 25, bmpReady && imuReady ? 20 : 0, 0);
  const char *header = "ms,temp_C,pressure_hPa,altitude_m,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps";
  Serial.println(header);
  FlightSerial.println(header);
}

void loop() {
  if (millis() - lastSample < SAMPLE_PERIOD_MS) return;
  lastSample = millis();
  float t=NAN, p=NAN, alt=NAN, ax=NAN, ay=NAN, az=NAN, gx=NAN, gy=NAN, gz=NAN;
  bool bOK = bmpReady && readBMP(t,p,alt);
  bool iOK = imuReady && readIMU(ax,ay,az,gx,gy,gz);
  if (!bOK || !iOK) setStatus(25, 0, 0); else setStatus(0, 20, 0);
  char line[200];
  snprintf(line, sizeof(line), "%lu,%.2f,%.2f,%.2f,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f",
           (unsigned long)millis(),t,p,alt,ax,ay,az,gx,gy,gz);
  Serial.println(line);
  FlightSerial.println(line);
}
