#include "DHT.h"
#include <FirebaseClient.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <Arduino.h>

#define DHTPIN 4
#define DHTTYPE DHT11
#define SENSOR_PIN 2
#define uS_TO_S_FACTOR 1000000
#define LIGHT_SLEEP_TIMER 300 * uS_TO_S_FACTOR
#define DEEP_SLEEP_TIMER 3600 * uS_TO_S_FACTOR
#define TIME_TO_SLEEP 5

#define MAX_READINGS 10  
RTC_DATA_ATTR struct SensorData {
    uint32_t timestamp;  // Time when added (millis)
    float temp;
    float hum;         // Sensor reading
} sensorData[MAX_READINGS];
RTC_DATA_ATTR int dataCount = 0;

RTC_DATA_ATTR int counter = 0;
RTC_DATA_ATTR int hourscounter = 0;
RTC_DATA_ATTR bool onehour = false;
RTC_DATA_ATTR bool buttonPressed = false;
RTC_DATA_ATTR bool deepSleep = false;
RTC_DATA_ATTR bool lightSleep = false;

float temperature[5] = {0};
float humidity[5] = {0};
float lastTempReading = 0;
float lastHumReading = 0;
DHT dht(DHTPIN, DHTTYPE);

WiFiClientSecure ssl;
DefaultNetwork network;
AsyncClientClass client(ssl, getNetwork(network));
FirebaseApp app;
RealtimeDatabase Database;
AsyncResult result;
NoAuth noAuth;

const char* ssid = "FRIevent";
const char* password = "1program3R";
const char* firebaseHost = "https://arduino-1910a-default-rtdb.europe-west1.firebasedatabase.app";

void IRAM_ATTR sensor_isr(){
  buttonPressed = true;
  counter = 0;
  onehour = false;
  hourscounter = 0;
  Serial.println("@");

}
void log(char* log){
  DynamicJsonDocument doc(200);
  String jsonData;
  doc["log"] = log;
  doc["time"] = millis();
  serializeJson(doc, jsonData);
  for (int i = 0; i<3; i++){
    String name = Database.push<object_t>(client, "/firebasePathLog", object_t(jsonData));
    if(client.lastError().code() == 0){
      Firebase.printf("Log data sent: %s\n", name.c_str());
      return;
    }else{
      unsigned long startAttemptTime = millis();
      int timeout = 1500;
      while (WiFi.status() != WL_CONNECTED && millis() - startAttemptTime < timeout) {
        Serial.print(".");
        delay(100);
      }
        Serial.printf("Retrying sending log data for %d/3. time.\n", i+1);
      }
  }
  Serial.printf("Log data not sent :(\n");
}

void setup() {
  Serial.begin(9600);
  dht.begin();
  pinMode(SENSOR_PIN, INPUT_PULLUP); // Set GPIO2 as an input

  connectWiFi(); //Connect WIFI
  /*
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  Serial.println("\nConnecting to WiFi...");

  while (WiFi.status() != WL_CONNECTED) {
      Serial.print(".");
      delay(100);
  }
  Serial.println("\nConnected to WiFi");
  Serial.print("Local ESP32 IP: ");
  Serial.println(WiFi.localIP());
  */
  ssl.setInsecure();
  Serial.println("\nInitializing Firebase...");
  initializeApp(client, app, getAuth(noAuth));
  app.getApp<RealtimeDatabase>(Database);
  Database.url(firebaseHost);
  client.setAsyncResult(result);

  esp_sleep_wakeup_cause_t wakeup_reason = esp_sleep_get_wakeup_cause();
  if (wakeup_reason == ESP_SLEEP_WAKEUP_EXT1) {
    Serial.println("Woken up from deep sleep by external interrupt");
    buttonPressed = true; 
    sensor_isr(); // Manually call th sensor_isr()
    deepSleep = true;
    log("DSwakeUpButton");
    } else {
    log("DSwakeUpTime");
  }
  

  dht.begin();
  // esp_sleep_enable_ext0_wakeup((gpio_num_t)SENSOR_PIN, HIGH);
  //esp_sleep_enable_ext1_wakeup(1ULL << SENSOR_PIN, ESP_EXT1_WAKEUP_ANY_HIGH);
    // esp_sleep_enable_timer_wakeup(TIME_TO_SLEEP * uS_TO_S_FACTOR);
    // Serial.println("Setup ESP32 to sleep for every " + String(TIME_TO_SLEEP) + " seconds");
  
}
void loop() {
  if(!deepSleep && lightSleep){
    log("LSwakeUp");
    lightSleep = false;
  }
  // when woken up by interrupt it reads sensor and sends data this sampling does not count towards first hour sensing every 5 minutes
  if(buttonPressed){
    Serial.println("button was pressed!");
    buttonPressed = false;
    sample();
    counter--; //this sampling does not count towards first hour sensing every 5 minutes
  }
  // first hour of sampling every 5 min
  Serial.printf("counter: %d\n", counter);
  if(counter < 12){
    fiveminute_sampling();
  } else{
      onehour = true;
  }
  // continues five minute sampling if standard deviation of last 5 temperature or humidity readings is above 10%
  if(counter >= 12 && stdev()){
    fiveminute_sampling();
  }
  // repeat every hour for 5 hours or until interrupted
  Serial.printf("onehour: %d\n", (int)onehour);
  if(onehour){
    if(hourscounter < 5){
      onehour_sampling();
    } else{
      onehour = false;
      counter = 0;
    }
  }
 
}
// reads dht sensor, stores reading and sends data to database
void sample(){
  float temp = dht.readTemperature();
  float hum = dht.readHumidity();
  log("sensing");
  if (!isnan(temp) && !isnan(hum)) {
    Serial.print("Temperature: ");
    Serial.print(temp, 1);
    Serial.println(" C");
    Serial.print("Humidity: ");
    Serial.print(hum, 1);
    Serial.println(" %");
    // override oldest reading
    for (int i = 0; i < 4; i++){
      temperature[i] = temperature[i + 1];
      humidity[i] = humidity[i + 1];
    }
    //store new reading
    temperature[4]=temp;
    humidity[4]=hum;


  } else{
    Serial.println("Failed to read from DHT sensor.");
  }
  sendData(temp, hum);
}
void sendData(float temperature, float humidity) {
  connectWiFi(); //Turn wifi on to send data
  log("UnsentDataSend");
  // send all unsent readings 
  for(int i=0; i<=dataCount; i++){
    DynamicJsonDocument doc(200);
    String jsonData;
    uint32_t currentTime = esp_timer_get_time() / 1000000; // in seconds
    uint32_t timeLimit = 24 * 60 * 60;
    if((currentTime -  sensorData[i].timestamp) >= timeLimit){
      // overwrite reading older then 24 hours
      sensorData[i].temp = sensorData[i + 1].temp;
      sensorData[i].hum = sensorData[i + 1].hum;
      i--; dataCount--;
      continue;
    }
    doc["temperature"] = sensorData[i].timestamp;;
    doc["humidity"] = sensorData[i].timestamp;;
    serializeJson(doc, jsonData);
    for (int i = 0; i<3; i++){
      String name = Database.push<object_t>(client, "/measurements", object_t(jsonData));
      if(client.lastError().code() == 0){
        Firebase.printf("Data sent: %s\n", name.c_str());
        // overwrite sent readings
        sensorData[i].temp = sensorData[i + 1].temp;
        sensorData[i].hum = sensorData[i + 1].hum;
        i--; dataCount--;
        break;
      }else{
        unsigned long startAttemptTime = millis();
        int timeout = 15000;
        while (WiFi.status() != WL_CONNECTED && millis() - startAttemptTime < timeout) {
          Serial.print(".");
          delay(100);
        }
          Serial.printf("Retrying sending data for %d/3. time.\n", i+1);
        }
    }

  }
  log("LastReadingSend");
  // send last reading
  DynamicJsonDocument doc2(200);
  doc2["temperature"] = temperature;
  doc2["humidity"] = humidity;
  String jsonData;
  serializeJson(doc2, jsonData);
  for (int i = 0; i<3; i++){
    String name = Database.push<object_t>(client, "/measurements", object_t(jsonData));
    if(client.lastError().code() == 0){
      Firebase.printf("Data sent: %s\n", name.c_str());
      return;
    }else{
      unsigned long startAttemptTime = millis();  // Start time
      int timeout = 1500;
      while (WiFi.status() != WL_CONNECTED && millis() - startAttemptTime < timeout) {
        Serial.print(".");
        delay(100);
      }
      Serial.printf("Retrying sending data for %d/5. time.\n", i+1);
    }
  }
  Serial.println("Measurment not sent :( . Trying later.");
  // save last reading and time stamp if not sent if table is full overwrite oldest reading
  if (dataCount < MAX_READINGS) {
    sensorData[dataCount].timestamp = millis();
    sensorData[dataCount].temp = temperature;
    sensorData[dataCount].hum = humidity;
    dataCount++;
  }else{
    for(int i =1; i<10; i++){
      sensorData[i-1].timestamp = sensorData[i].timestamp;
      sensorData[i-1].temp = sensorData[i].temp;
      sensorData[i-1].hum = sensorData[i].hum;
    }
    sensorData[dataCount].timestamp = millis();
    sensorData[dataCount].temp = temperature;
    sensorData[dataCount].hum = humidity;
  }
  disconnectWiFi(); //Turn wifi of when not needed
}

bool stdev(){
  float temp_mean = 0;
  float hum_mean = 0;
  float temp_sum = 0;
  float hum_sum = 0;
  float temp_stdev = 0;
  float hum_stdev = 0;
  for(int i = 0; i < 5; i++){
    temp_mean += temperature[i];
    hum_mean += humidity[i];
  }
  temp_mean /= 5;
  hum_mean /= 5;

  for(int i = 0; i < 5; i++){
    temp_sum += pow(temperature[i] - temp_mean, 2);
    hum_sum += pow(humidity[i] - hum_mean, 2);
  }

  temp_stdev =  sqrt(temp_sum / 5);
  hum_stdev = sqrt(hum_sum / 5);

  return (temp_stdev > temp_mean * 0.1 || hum_stdev > hum_mean * 0.1);
}

void fiveminute_sampling(){
  Serial.printf("Entering five minutes sampling (round %d)\n", counter);
  sample();
  
  Serial.printf("Entering Light Sleep for %d seconds...\n", 5);
  delay(200);
  esp_sleep_enable_timer_wakeup(LIGHT_SLEEP_TIMER); //300000000
  hourscounter=0;
  counter++;
  lightSleep = true;
  esp_light_sleep_start();
  
}

void onehour_sampling(){
  Serial.printf("Entering one hour sampling (round %d)\n", hourscounter);
  sample();

  Serial.printf("Entering Deep Sleep for %d seconds...\n", 10);
  delay(200);
  attachInterrupt(digitalPinToInterrupt(SENSOR_PIN), sensor_isr, RISING); //ensure interrupt is enabled
  esp_sleep_enable_ext1_wakeup(1ULL << SENSOR_PIN, ESP_EXT1_WAKEUP_ANY_HIGH); //enable wakeup only for deep sleep
  esp_sleep_enable_timer_wakeup(DEEP_SLEEP_TIMER); //3600000000
  hourscounter++;
  deepSleep = true;
  esp_deep_sleep_start();
  detachInterrupt(digitalPinToInterrupt(SENSOR_PIN)); //disable interrupt before light sleep
}

void connectWiFi() {
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid, password);
    Serial.println("\nConnecting to WiFi...");

    while (WiFi.status() != WL_CONNECTED) {
        Serial.print(".");
        delay(100);
    }
    Serial.println("\nConnected to WiFi");
    Serial.print("Local ESP32 IP: ");
    Serial.println(WiFi.localIP());
}

void disconnectWiFi() {
    Serial.println("Disconnecting WiFi...");
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
}