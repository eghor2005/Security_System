#include <WiFi.h>
#include <TFT_eSPI.h>
#include <TJpg_Decoder.h>

// ========== НАСТРОЙКИ Wi-Fi ==========
const char* ssid = "Keenetic-8213";
const char* password = "Mb3Ksa8P";

// ========== АДРЕС КАМЕРЫ (MJPEG поток) ==========
const char* cameraHost = "192.168.1.145";
const int cameraPort = 81;              // Порт для MJPEG-потока
const char* cameraPath = "/stream";     // Путь к MJPEG-потоку

// ========== НАСТРОЙКИ ДИСПЛЕЯ ==========
TFT_eSPI tft = TFT_eSPI();

// ========== БУФЕРЫ ==========
WiFiClient client;
uint8_t* jpegBuffer = NULL;
int bufferSize = 0;
int frameNumber = 0;

// ========== СТАТИСТИКА ==========
int frameCount = 0;
unsigned long lastFpsTime = 0;

// ========== НАСТРОЙКИ ОПТИМИЗАЦИИ ==========
const int MAX_IMAGE_SIZE = 50000;       // Максимальный размер кадра
const int CONNECTION_TIMEOUT = 5000;
const int READ_TIMEOUT = 3000;

// ========== CALLBACK ДЛЯ ОТРИСОВКИ ==========
bool tft_output(int16_t x, int16_t y, uint16_t w, uint16_t h, uint16_t* bitmap) {
    if (y >= tft.height()) return 0;
    tft.pushImage(x, y, w, h, bitmap);
    return 1;
}

// ========== SETUP ==========
void setup() {
    Serial.begin(115200);
    
    // Инициализация дисплея
    tft.init();
    tft.setRotation(1);
    tft.fillScreen(TFT_BLACK);
    tft.setSwapBytes(true);
    
    // Настройка JPEG декодера
    TJpgDec.setJpgScale(1);
    TJpgDec.setCallback(tft_output);
    
    // Подключение к Wi-Fi
    WiFi.begin(ssid, password);
    Serial.print("Подключаюсь к Wi-Fi");
    while (WiFi.status() != WL_CONNECTED) {
        delay(500);
        Serial.print(".");
    }
    Serial.println("\nWiFi подключён!");
    Serial.print("IP: ");
    Serial.println(WiFi.localIP());
    Serial.println("MJPEG поток запущен!");
    
    lastFpsTime = millis();
    
    // Первое подключение к MJPEG-потоку
    connectToStream();
}

// ========== LOOP ==========
void loop() {
    // Поддерживаем соединение и читаем кадры
    if (!client.connected()) {
        Serial.println("Переподключение к потоку...");
        connectToStream();
        delay(1000);
        return;
    }
    
    // Читаем один MJPEG-кадр
    if (readMJPEGFrame()) {
        // Кадр получен и отображён
        frameCount++;
        if (millis() - lastFpsTime >= 1000) {
            Serial.printf("FPS: %d\n", frameCount);
            frameCount = 0;
            lastFpsTime = millis();
        }
    }
}

// ========== ПОДКЛЮЧЕНИЕ К MJPEG-ПОТОКУ ==========
void connectToStream() {
    if (client.connected()) {
        client.stop();
        delay(10);
    }
    
    Serial.println("Подключение к камере...");
    Serial.print("IP: ");
    Serial.print(cameraHost);
    Serial.print(":");
    Serial.println(cameraPort);
    
    if (!client.connect(cameraHost, cameraPort)) {
        Serial.println("❌ Ошибка подключения к камере");
        Serial.print("Статус: ");
        
        return;
    }
    
    Serial.println("✅ Соединение установлено!");
    
    // Отправка HTTP-запроса на MJPEG-поток
    client.print("GET ");
    client.print(cameraPath);
    client.print(" HTTP/1.1\r\n");
    client.print("Host: ");
    client.print(cameraHost);
    client.print("\r\n");
    client.print("Connection: keep-alive\r\n");
    client.print("\r\n");
    client.flush();
    
    Serial.println("✅ Запрос отправлен");
    
    // Пропускаем заголовки HTTP-ответа
    skipHTTPHeaders();
}

// ========== ПРОПУСК HTTP-ЗАГОЛОВКОВ ==========
void skipHTTPHeaders() {
    unsigned long timeout = millis();
    while (client.connected() && (millis() - timeout) < CONNECTION_TIMEOUT) {
        if (client.available()) {
            String line = client.readStringUntil('\n');
            if (line.length() == 1 && line[0] == '\r') {
                break;  // Конец заголовков
            }
            timeout = millis();  // Сброс таймаута
        }
    }
}

// ========== ЧТЕНИЕ ОДНОГО MJPEG-КАДРА ==========
bool readMJPEGFrame() {
    // Ищем начало JPEG (маркер FF D8)
    uint8_t marker = 0;
    unsigned long timeout = millis();
    
    // Ждем начало JPEG
    while (client.connected() && (millis() - timeout) < READ_TIMEOUT) {
        if (client.available()) {
            marker = client.read();
            if (marker == 0xFF && client.available()) {
                marker = client.read();
                if (marker == 0xD8) {  // Начало JPEG
                    break;
                }
            }
            timeout = millis();
        }
    }
    
    if (marker != 0xD8) {
        return false;
    }
    
    // Собираем JPEG-данные до маркера FF D9 (конец JPEG)
    // Используем динамический буфер
    if (jpegBuffer == NULL) {
        jpegBuffer = (uint8_t*)malloc(MAX_IMAGE_SIZE);
        if (!jpegBuffer) {
            Serial.println("Ошибка выделения памяти");
            return false;
        }
        bufferSize = MAX_IMAGE_SIZE;
    }
    
    int index = 0;
    jpegBuffer[index++] = 0xFF;
    jpegBuffer[index++] = 0xD8;
    
    bool endOfJPEG = false;
    timeout = millis();
    
    while (client.connected() && !endOfJPEG && (millis() - timeout) < READ_TIMEOUT) {
        if (client.available()) {
            uint8_t b = client.read();
            
            // Проверка на конец JPEG (FF D9)
            if (b == 0xFF && client.available()) {
                uint8_t next = client.read();
                if (next == 0xD9) {
                    // Конец JPEG
                    if (index < bufferSize) {
                        jpegBuffer[index++] = 0xFF;
                        jpegBuffer[index++] = 0xD9;
                    }
                    endOfJPEG = true;
                    break;
                } else {
                    // Не конец, сохраняем оба байта
                    if (index < bufferSize) {
                        jpegBuffer[index++] = 0xFF;
                        jpegBuffer[index++] = next;
                    }
                }
            } else {
                // Обычный байт
                if (index < bufferSize) {
                    jpegBuffer[index++] = b;
                }
            }
            timeout = millis();
        }
    }
    
    if (endOfJPEG && index > 10) {
        // Отрисовка JPEG
        TJpgDec.drawJpg(0, 0, jpegBuffer, index);
        return true;
    }
    
    return false;
}