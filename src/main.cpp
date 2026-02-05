// Enable debug console
#define ERA_DEBUG

/* Define MQTT host */
#define DEFAULT_MQTT_HOST "mqtt1.eoh.io"

// You should get Auth Token in the ERa App or ERa Dashboard
#define ERA_AUTH_TOKEN "e917e9a4-2b4e-43cc-b553-d4870d4afd7f"

/* Define setting button */
// #define BUTTON_PIN              0

#if defined(BUTTON_PIN)
// Active low (false), Active high (true)
#define BUTTON_INVERT false
#define BUTTON_HOLD_TIMEOUT 5000UL

// This directive is used to specify whether the configuration should be erased.
// If it's set to true, the configuration will be erased.
#define ERA_ERASE_CONFIG false
#endif

#include <Arduino.h>
#include <ERa.hpp>
#include <Utility/Base64.hpp>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "soc/soc.h"
#include "soc/rtc_cntl_reg.h"
#include "esp_camera.h"
#include "SD_MMC.h" // SD card library
#include "time.h"   // Time library for file naming

// OPTIMIZATION: Use PSRAM for image buffer if available
#define USE_PSRAM_FOR_BUFFER 1
const int CAPTURE_PIN = 13;
//========================================
const char *ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 25200; // GMT+7 (Vietnam time: 7*3600)
const int daylightOffset_sec = 0;

//======================================== CAMERA_MODEL_AI_THINKER GPIO.
#define PWDN_GPIO_NUM 32
#define RESET_GPIO_NUM -1
#define XCLK_GPIO_NUM 0
#define SIOD_GPIO_NUM 26
#define SIOC_GPIO_NUM 27

#define Y9_GPIO_NUM 35
#define Y8_GPIO_NUM 34
#define Y7_GPIO_NUM 39
#define Y6_GPIO_NUM 36
#define Y5_GPIO_NUM 21
#define Y4_GPIO_NUM 19
#define Y3_GPIO_NUM 18
#define Y2_GPIO_NUM 5
#define VSYNC_GPIO_NUM 25
#define HREF_GPIO_NUM 23
#define PCLK_GPIO_NUM 22
//========================================

//======================================== Enter your WiFi ssid and password.
const char ssid[] = "eoh.io";
const char pass[] = "Eoh@2020";
//========================================
//======================================== Variables for Timer/Millis.
unsigned long previousMillis = 0;
// OPTIMIZATION: Increased interval for better performance
const int Interval = 20; //--> Capture and Send a photo every 5 seconds
//========================================

#define START_V_PIN 0 // Start from V0

// OPTIMIZATION: Increased chunk size for faster transmission
#define MAX_VIRTUAL_PIN_SIZE 70000

// Maximum number of Virtual Pins that can be used
#define MAX_VIRTUAL_PINS 100

// Variable to set capture photo with LED Flash.
bool LED_Flash_ON = true;
unsigned long lastCleanTime = 0;
const unsigned long cleanInterval = 20 * 60 * 1000; // 20 mins

#define FLASH_LED_PIN 4
WiFiClient mbTcpClient;

#if defined(ERA_AUTOMATION)
#include <Automation/ERaSmart.hpp>

#if defined(ESP32) || defined(ESP8266)
#include <Time/ERaEspTime.hpp>
ERaEspTime syncTime;
#else
#define USE_BASE_TIME

#include <Time/ERaBaseTime.hpp>
ERaBaseTime syncTime;
#endif

ERaSmart smart(ERa, syncTime);
#endif

#if defined(BUTTON_PIN)
#include <ERa/ERaButton.hpp>

ERaButton button;

#if ERA_VERSION_NUMBER >= ERA_VERSION_VAL(1, 2, 0)
static void eventButton(uint8_t pin, ButtonEventT event)
{
  if (event != ButtonEventT::BUTTON_ON_HOLD)
  {
    return;
  }
  ERa.switchToConfig(ERA_ERASE_CONFIG);
  (void)pin;
}
#else
static void eventButton(ButtonEventT event)
{
  if (event != ButtonEventT::BUTTON_ON_HOLD)
  {
    return;
  }
  ERa.switchToConfig(ERA_ERASE_CONFIG);
}
#endif

#if defined(ESP32)
#include <pthread.h>

pthread_t pthreadButton;

static void *handlerButton(void *args)
{
  for (;;)
  {
    button.run();
    ERaDelay(10);
  }
  pthread_exit(NULL);
}

void initButton()
{
  pinMode(BUTTON_PIN, INPUT);
  button.setButton(BUTTON_PIN, digitalRead, eventButton,
                   BUTTON_INVERT)
      .onHold(BUTTON_HOLD_TIMEOUT);
  pthread_create(&pthreadButton, NULL, handlerButton, NULL);
}
#elif defined(ESP8266)
#include <Ticker.h>

Ticker ticker;

static void handlerButton()
{
  button.run();
}

void initButton()
{
  pinMode(BUTTON_PIN, INPUT);
  button.setButton(BUTTON_PIN, digitalRead, eventButton,
                   BUTTON_INVERT)
      .onHold(BUTTON_HOLD_TIMEOUT);
  ticker.attach_ms(100, handlerButton);
}
#elif defined(ARDUINO_AMEBA)
#include <GTimer.h>

const uint32_t timerIdButton{0};

static void handlerButton(uint32_t data)
{
  button.run();
  (void)data;
}

void initButton()
{
  pinMode(BUTTON_PIN, INPUT);
  button.setButton(BUTTON_PIN, digitalReadArduino, eventButton,
                   BUTTON_INVERT)
      .onHold(BUTTON_HOLD_TIMEOUT);
  GTimer.begin(timerIdButton, (100 * 1000), handlerButton);
}
#endif
#endif

/* This function will run every time ERa is connected */
ERA_CONNECTED()
{
  ERA_LOG(ERA_PSTR("ERa"), ERA_PSTR("ERa connected!"));
}

/* This function will run every time ERa is disconnected */
ERA_DISCONNECTED()
{
  ERA_LOG(ERA_PSTR("ERa"), ERA_PSTR("ERa disconnected!"));
}

/* This function print uptime every second */
void timerEvent()
{
  ERA_LOG(ERA_PSTR("Timer"), ERA_PSTR("Uptime: %d"), ERaMillis() / 1000L);
}

//===================== Time initialization function =========================
void initTime()
{
  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);

  struct tm timeinfo;
  int retry = 0;
  while (!getLocalTime(&timeinfo) && retry < 5)
  {
    Serial.println("Failed to obtain time, retrying...");
    delay(1000);
    retry++;
  }

  if (retry >= 5)
  {
    Serial.println("Could not get time from NTP. Check your internet connection.");
  }
  else
  {
    Serial.println("Time synchronized successfully");
  }
}

//======================= SD Card =========================================
String getFileName()
{
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo))
  {
    Serial.println("Failed to obtain time");
    return String("photo_") + String(millis()) + ".jpg";
  }
  char timeStringBuff[50];
  strftime(timeStringBuff, sizeof(timeStringBuff), "%Y%m%d_%H%M%S", &timeinfo);
  return String("/photo_") + String(timeStringBuff) + ".jpg";
}

//======================= init SDCard Function ==============================
static esp_err_t init_sdcard()
{
  // Initialize with one-bit mode
  if (!SD_MMC.begin("/sdcard", true))
  {
    Serial.println("Failed to mount SD card VFAT filesystem.");
    Serial.println("Please check if:");
    Serial.println("1. SD Card is properly inserted");
    Serial.println("2. SD Card pins are properly connected");
    return ESP_FAIL;
  }

  uint8_t cardType = SD_MMC.cardType();
  if (cardType == CARD_NONE)
  {
    Serial.println("No SD card attached");
    return ESP_FAIL;
  }

  Serial.print("SD Card Type: ");
  if (cardType == CARD_MMC)
  {
    Serial.println("MMC");
  }
  else if (cardType == CARD_SD)
  {
    Serial.println("SDSC");
  }
  else if (cardType == CARD_SDHC)
  {
    Serial.println("SDHC");
  }
  else
  {
    Serial.println("UNKNOWN");
  }

  uint64_t cardSize = SD_MMC.cardSize() / (1024 * 1024);
  Serial.printf("SD Card Size: %lluMB\n", cardSize);

  // Try creating a test file to check write permissions
  File testFile = SD_MMC.open("/test.txt", FILE_WRITE);
  if (!testFile)
  {
    Serial.println("Failed to create test file - Check SD card write permissions");
    return ESP_FAIL;
  }
  testFile.close();
  SD_MMC.remove("/test.txt");

  return ESP_OK;
}

//================ Function to save photo to SD Card===========
bool savePhotoToSD(camera_fb_t *fb)
{
  String path = getFileName();
  Serial.printf("Picture file name: %s\n", path.c_str());

  File file = SD_MMC.open(path.c_str(), FILE_WRITE);
  if (!file)
  {
    Serial.println("Failed to open file in writing mode");
    // Try creating directory if it doesn't exist
    if (!SD_MMC.mkdir("/photos"))
    {
      Serial.println("Failed to create photos directory");
      return false;
    }
    // Try opening file again
    file = SD_MMC.open(path.c_str(), FILE_WRITE);
    if (!file)
    {
      return false;
    }
  }

  size_t written = file.write(fb->buf, fb->len);
  file.close();

  if (written != fb->len)
  {
    Serial.println("Failed to write complete file");
    return false;
  }

  Serial.printf("Saved file: %s, size: %u bytes\n", path.c_str(), fb->len);
  return true;
}

//========== Function to send image via VirtualPin E-Ra IoT Platform =============
bool autoCaptureMode = false;
bool isImageUploadComplete = true;
bool isSendingImage = false;
int currentChunk = 0;
int totalChunks = 0;
char *imageBuffer = nullptr;
int imageLength = 0;
unsigned long lastSendTime = 0;

// OPTIMIZATION: Improved variables for faster transmission
const int chunkSize = 70000;
unsigned long uploadStartTime = 0;
const unsigned long uploadTimeout = 60000; // 60s timeout
unsigned long lastUploadTime = 0;
const unsigned long uploadInterval = 10;

const int sendIntervalTime = 0; // Set to 0 for maximum throughput

// Variables for tracking ACKs and retransmissions
int lastAckedChunk = -1;
int retransmissionCount = 0;
const int maxRetransmissions = 3;
bool waitingForAck = false;

// OPTIMIZATION: Optimized base64 encoding with PSRAM support
void optimizedBase64Encode(camera_fb_t *fb, char **encodedOutput, int *outputLength)
{
  int encodedLength = base64_enc_len(fb->len);
  char *encodedImage = nullptr;

#if USE_PSRAM_FOR_BUFFER
  if (psramFound())
  {
    // Use PSRAM if available for better performance
    encodedImage = (char *)ps_malloc(encodedLength + 1);
  }
  else
  {
    encodedImage = (char *)malloc(encodedLength + 1);
  }
#else
  encodedImage = (char *)malloc(encodedLength + 1);
#endif

  if (encodedImage == nullptr)
  {
    Serial.println("Failed to allocate memory for base64 encoding");
    *encodedOutput = nullptr;
    *outputLength = 0;
    return;
  }

  // OPTIMIZATION: Use efficient base64 encoding
  base64_encode(encodedImage, (char *)fb->buf, fb->len);
  encodedImage[encodedLength] = '\0'; // Ensure string termination

  *encodedOutput = encodedImage;
  *outputLength = encodedLength;
}

// Function to start image sending process
void startSendingImage(camera_fb_t *fb)
{
  // OPTIMIZATION: Use optimized base64 encoding function
  optimizedBase64Encode(fb, &imageBuffer, &imageLength);
  if (imageBuffer == nullptr)
  {
    Serial.println("Base64 encoding failed");
    return;
  }

  totalChunks = ceil((float)imageLength / MAX_VIRTUAL_PIN_SIZE);
  currentChunk = 0;
  lastAckedChunk = -1;
  isSendingImage = true;
  waitingForAck = false;
  lastSendTime = 0;
  uploadStartTime = millis();

  // Send metadata with base64 size
  String metadata = "{\"total_parts\":" + String(totalChunks) +
                    ",\"size\":" + String(fb->len) +
                    ",\"base64_size\":" + String(imageLength) +
                    ",\"timestamp\":" + String(millis()) + "}";
  ERa.virtualWrite(V0, metadata.c_str());
  Serial.println("Metadata sent");
  Serial.printf("Image will be sent in %d chunks\n", totalChunks);
}

void handleSendingImage()
{
  if (!isSendingImage)
    return;

  // Check for upload timeout
  if (millis() - uploadStartTime > uploadTimeout)
  {
    Serial.println("Upload timeout reached. Aborting.");
    isSendingImage = false;
    isImageUploadComplete = false;
    free(imageBuffer);
    imageBuffer = nullptr;
    return;
  }

  if (waitingForAck && (millis() - lastSendTime > 100)) // Reduced timeout
  {
    if (retransmissionCount >= maxRetransmissions)
    {
      Serial.printf("Maximum retransmissions reached for chunk %d. Moving on.\n", currentChunk);
      waitingForAck = false;
      currentChunk++;
      retransmissionCount = 0;
    }
    else
    {
      Serial.printf("No ACK for chunk %d (attempt %d)\n", currentChunk, retransmissionCount + 1);

      int offset = currentChunk * MAX_VIRTUAL_PIN_SIZE;
      int currentSize = min(imageLength - offset, MAX_VIRTUAL_PIN_SIZE);

      // Create chunk data string with sequence ID: "sequence_id:base64_part"
      String data = String(currentChunk) + ":" + String(imageBuffer + offset, currentSize);
      ERa.virtualWrite(V0, data.c_str());

      lastSendTime = millis();
      retransmissionCount++;
      return;
    }
  }

  // Don't send if we're waiting for ACK or if not enough time has passed
  if (waitingForAck || (millis() - lastSendTime < sendIntervalTime))
  {
    return;
  }

  // Check if we've completed sending all chunks
  if (currentChunk >= totalChunks)
  {
    // OPTIMIZATION: Send END signal faster with fewer retries
    String endSignal = "END:" + String(totalChunks);
    ERa.virtualWrite(V0, endSignal.c_str());
    delay(10);
    ERa.virtualWrite(V0, endSignal.c_str()); // One retry is enough

    Serial.println("\nImage transmission completed");
    isSendingImage = false;
    isImageUploadComplete = true;
    free(imageBuffer);
    imageBuffer = nullptr;
    lastUploadTime = millis();
    return;
  }

  // Send the next chunk
  int offset = currentChunk * MAX_VIRTUAL_PIN_SIZE;
  int currentSize = min(imageLength - offset, MAX_VIRTUAL_PIN_SIZE);

  // Create chunk data string with sequence ID
  String data = String(currentChunk) + ":" + String(imageBuffer + offset, currentSize);
  ERa.virtualWrite(V0, data.c_str());

  // Print progress indicator only occasionally to reduce serial overhead
  if (currentChunk % 10 == 0 || currentChunk == totalChunks - 1)
  {
    Serial.printf("Sending %d/%d (%.1f%%)\n",
                  currentChunk,
                  totalChunks,
                  (float)currentChunk * 100.0 / totalChunks);
  }

  waitingForAck = true;
  lastSendTime = millis();
  retransmissionCount = 0;
}

// OPTIMIZATION: Camera initialization and configuration function
void initCamera()
{
  camera_config_t config;
  config.ledc_channel = LEDC_CHANNEL_0;
  config.ledc_timer = LEDC_TIMER_0;
  config.pin_d0 = Y2_GPIO_NUM;
  config.pin_d1 = Y3_GPIO_NUM;
  config.pin_d2 = Y4_GPIO_NUM;
  config.pin_d3 = Y5_GPIO_NUM;
  config.pin_d4 = Y6_GPIO_NUM;
  config.pin_d5 = Y7_GPIO_NUM;
  config.pin_d6 = Y8_GPIO_NUM;
  config.pin_d7 = Y9_GPIO_NUM;
  config.pin_xclk = XCLK_GPIO_NUM;
  config.pin_pclk = PCLK_GPIO_NUM;
  config.pin_vsync = VSYNC_GPIO_NUM;
  config.pin_href = HREF_GPIO_NUM;
  config.pin_sscb_sda = SIOD_GPIO_NUM;
  config.pin_sscb_scl = SIOC_GPIO_NUM;
  config.pin_pwdn = PWDN_GPIO_NUM;
  config.pin_reset = RESET_GPIO_NUM;
  config.xclk_freq_hz = 20000000; // OPTIMIZATION: Max clock for best performance
  config.pixel_format = PIXFORMAT_JPEG;

  // OPTIMIZATION: Better memory usage and speed trade-off
  if (psramFound())
  {
    config.frame_size = FRAMESIZE_SVGA; // 800x600 - Better balance
    config.jpeg_quality = 12;           // Higher quality (lower number)
    config.fb_count = 1;                // Reduced to 1 to prevent stale buffered images
  }
  else
  {
    config.frame_size = FRAMESIZE_VGA; // 480x320 if no PSRAM
    config.jpeg_quality = 15;
    config.fb_count = 1;
  }

  // Initialize camera
  esp_err_t err = esp_camera_init(&config);
  if (err != ESP_OK)
  {
    Serial.printf("Camera init failed with error 0x%x", err);
    Serial.println("\nRestarting the ESP32 CAM.");
    delay(10);
    ESP.restart();
  }

  // Adjust camera sensor settings for better image quality
  sensor_t *s = esp_camera_sensor_get();
  if (s)
  {
    s->set_brightness(s, 1);                 // Increase brightness slightly
    s->set_contrast(s, 1);                   // Increase contrast slightly
    s->set_saturation(s, 0);                 // Normal saturation
    s->set_special_effect(s, 0);             // No special effects
    s->set_whitebal(s, 1);                   // Enable white balance
    s->set_awb_gain(s, 1);                   // Enable AWB gain
    s->set_wb_mode(s, 0);                    // Auto white balance
    s->set_exposure_ctrl(s, 1);              // Auto exposure
    s->set_aec2(s, 1);                       // Auto exposure DSP
    s->set_ae_level(s, 0);                   // Default AE level
    s->set_aec_value(s, 300);                // Auto exposure value
    s->set_gain_ctrl(s, 1);                  // Auto gain control
    s->set_agc_gain(s, 0);                   // Auto gain control gain
    s->set_gainceiling(s, (gainceiling_t)0); // Auto gain ceiling
    s->set_bpc(s, 1);                        // Black pixel correction
    s->set_wpc(s, 1);                        // White pixel correction
    s->set_raw_gma(s, 1);                    // GMA correction
    s->set_lenc(s, 1);                       // Lens correction
    s->set_hmirror(s, 0);                    // No horizontal mirror
    s->set_vflip(s, 0);                      // No vertical flip
    s->set_dcw(s, 1);                        // Downsize enable
    s->set_colorbar(s, 0);                   // No test pattern

    if (psramFound())
    {
      s->set_framesize(s, FRAMESIZE_SVGA); // 800x600
    }
    else
    {
      s->set_framesize(s, FRAMESIZE_VGA); // 640x480
    }
  }

  Serial.println("Camera setup successful.");
}

//=================== Capture and send photo ==================
void captureAndSendPhoto()
{
  // Don't try to capture if already sending
  if (isSendingImage)
  {
    return;
  }
  if (LED_Flash_ON)
  {
    digitalWrite(FLASH_LED_PIN, HIGH);
    delay(20); // OPTIMIZATION: Reduced flash delay
  }

  Serial.println("Taking a photo...");

  // OPTIMIZATION: Flush the camera buffer to ensure we capture a FRESH image.
  // The ESP32 camera driver buffers frames. If we haven't read in a while (e.g. 2s),
  // the buffer likely contains an old frame. We read and discard it.
  camera_fb_t *fb = NULL;
  fb = esp_camera_fb_get();
  if (fb)
  {
    esp_camera_fb_return(fb); // Discard the stale frame
    fb = NULL;
  }

  // Now capture the actual fresh frame
  fb = esp_camera_fb_get();
  if (!fb)
  {
    Serial.println("Camera capture failed - switching to higher speed");
    esp_camera_deinit();
    initCamera(); // Re-initialize camera with optimized settings
    fb = esp_camera_fb_get();
    if (!fb)
    {
      Serial.println("Camera capture still failed");
      Serial.println("Restarting the ESP32 CAM.");
      delay(100);
      ESP.restart();
      return;
    }
  }
  if (LED_Flash_ON)
  {
    digitalWrite(FLASH_LED_PIN, LOW);
  }

  Serial.println("Photo taken successfully.");

  // Save to SD Card (Optional - can be disabled for speed)
  if (savePhotoToSD(fb))
  {
    Serial.println("Saved to SD Card");
  }

  // Start sending image via E-Ra IoT Platform
  startSendingImage(fb);

  // Free camera memory
  esp_camera_fb_return(fb);
  digitalWrite(FLASH_LED_PIN, HIGH);
  delay(10);
  digitalWrite(FLASH_LED_PIN, LOW);
}
void cleanSDCard()
{
  File root = SD_MMC.open("/");
  File file = root.openNextFile();
  while (file)
  {
    String fileName = file.name();
    if (fileName.startsWith("/photo_") && fileName.endsWith(".jpg"))
    {
      String timeStr = fileName.substring(7, fileName.length() - 4);
      int splitIndex = timeStr.indexOf('_');
      if (splitIndex == -1)
      {
        file = root.openNextFile();
        continue;
      }
      String datePart = timeStr.substring(0, splitIndex);
      String timePart = timeStr.substring(splitIndex + 1);

      struct tm fileTm = {0};
      fileTm.tm_year = datePart.substring(0, 4).toInt() - 1900;
      fileTm.tm_mon = datePart.substring(4, 6).toInt() - 1;
      fileTm.tm_mday = datePart.substring(6, 8).toInt();
      fileTm.tm_hour = timePart.substring(0, 2).toInt();
      fileTm.tm_min = timePart.substring(2, 4).toInt();
      fileTm.tm_sec = timePart.substring(4, 6).toInt();
      time_t fileTime = mktime(&fileTm);

      struct tm nowTm;
      if (!getLocalTime(&nowTm))
      {
        Serial.println("Failed to get current time");
        break;
      }
      time_t now = mktime(&nowTm);

      if (now - fileTime > 24 * 3600)
      {
        if (SD_MMC.remove(fileName.c_str()))
        {
          Serial.printf("Deleted old file: %s\n", fileName.c_str());
        }
        else
        {
          Serial.printf("Failed to delete: %s\n", fileName.c_str());
        }
      }
    }
    file = root.openNextFile();
  }
  root.close();
}
//=================== SETUP ===================
void setup()
{
  /* Setup debug console */
#if defined(ERA_DEBUG)
  Serial.begin(115200);
  while (!Serial && millis() < 5000)
    ; // Short wait for serial
#endif

  // OPTIMIZATION: Disable brownout detector immediately
  WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);

  Serial.println("\nESP32-CAM Starting...");
  pinMode(FLASH_LED_PIN, OUTPUT);
  digitalWrite(FLASH_LED_PIN, LOW);
  pinMode(CAPTURE_PIN, INPUT);

#if defined(BUTTON_PIN)
  /* Initializing button. */
  initButton();
  /* Enable read/write WiFi credentials */
  ERa.setPersistent(true);
#endif

#if defined(USE_BASE_TIME)
  syncTime.setGetTimeCallback(getTimeCallback);
#endif

  /* Setup Client for Modbus TCP/IP */
  ERa.setModbusClient(mbTcpClient);

  /* Set scan WiFi. If activated, the board will scan
     and connect to the best quality WiFi. */
  ERa.setScanWiFi(true);

  /* Initializing the ERa library. */
  ERa.begin(ssid, pass);

  /* Setup timer called function every second */
  ERa.addInterval(1000L, timerEvent);

  // Initialize time
  Serial.println("Initializing time...");
  initTime();

  // Initialize SD Card
  Serial.println("Mounting SD card...");
  esp_err_t card_err = init_sdcard();
  if (card_err != ESP_OK)
  {
    Serial.printf("SD Card init failed with error 0x%x\n", card_err);
  }

  // Initialize Camera
  Serial.println("Setting up camera...");
  initCamera();

  // Signal ready with LED flash pattern
  for (int i = 0; i < 3; i++)
  {
    digitalWrite(FLASH_LED_PIN, HIGH);
    delay(10);
    digitalWrite(FLASH_LED_PIN, LOW);
    delay(10);
  }

  Serial.println("ESP32-CAM ready to capture and send photos!");
}

String imageUrl = "";
bool isViewingPeriod = false;
unsigned long viewingStartTime = 0;
const unsigned long viewingDuration = 10;

// OPTIMIZATION: Better handling of acknowledgments
ERA_WRITE(V0)
{
  String payload = param.getString();

  if (payload.startsWith("URL:"))
  {
    imageUrl = payload.substring(4);
    Serial.print("Image URL: ");
    Serial.println(imageUrl);

    // Start image viewing period
    isViewingPeriod = true;
    viewingStartTime = millis();
  }
}

// OPTIMIZATION: Optimized acknowledgment system
ERA_WRITE(V1)
{
  String ack = param.getString();
  if (ack.startsWith("ACK:"))
  {
    int ackedChunk = ack.substring(4).toInt();

    // Update last acknowledged chunk
    if (ackedChunk >= currentChunk)
    {
      lastAckedChunk = ackedChunk;
      currentChunk = ackedChunk + 1;
      waitingForAck = false;
      retransmissionCount = 0;
      lastSendTime = 0; // Send next chunk immediately
    }
    else if (ackedChunk < lastAckedChunk)
    {
      // Out-of-order ACK, might indicate network issues
      Serial.printf("Out-of-order ACK: %d (current: %d)\n", ackedChunk, currentChunk);
    }
  }
}

ERA_WRITE(V2)
{
  int value = param.getInt();
  autoCaptureMode = (value == 1);
  if (autoCaptureMode)
  {
    Serial.println("Auto Capture Mode: ENABLED");
  }
  else
  {
    Serial.println("Auto Capture Mode: DISABLED");
  }
}

// OPTIMIZATION: Task for handling WiFi and connection in background
TaskHandle_t connectionTaskHandle = NULL;

void connectionTask(void *parameter)
{
  for (;;)
  {
    if (WiFi.status() != WL_CONNECTED)
    {
      Serial.println("WiFi connection lost, attempting to reconnect");
      WiFi.reconnect();
    }
    vTaskDelay(5000 / portTICK_PERIOD_MS);
  }
}

//=================== LOOP ===================
void loop()
{
  ERa.run();

  // Create background task for connection monitoring if not already created
  if (connectionTaskHandle == NULL && WiFi.status() == WL_CONNECTED)
  {
    xTaskCreate(
        connectionTask,
        "ConnectionTask",
        5000,
        NULL,
        1,
        &connectionTaskHandle);
  }

  // Handle image sending immediately
  handleSendingImage();

  if (!isSendingImage && autoCaptureMode)
  {
    // Wait for 2 seconds after the last upload before taking another photo
    // This allows the network buffer to clear and ensures previous packets are fully sent
    if (millis() - lastUploadTime > 2000)
    {
      Serial.println("Auto Capture Mode Active: Taking photo...");
      captureAndSendPhoto();
    }
  }

  // Cleaning images on SDCard
  if (millis() - lastCleanTime >= cleanInterval)
  {
    Serial.println("Cleaning SD card...");
    cleanSDCard();
    lastCleanTime = millis();
  }
}