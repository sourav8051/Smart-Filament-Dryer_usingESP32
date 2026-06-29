#include <WiFi.h>
#include <WebServer.h>
#include <TM1637Display.h>
#include "DHT.h"

// --- WI-FI CREDENTIALS ---
const char* ssid = "Asus_2G";
const char* password = "Binomial123@";

// --- PIN CONFIGURATION ---
#define DHTPIN 23       
#define DHTTYPE DHT22   
#define HEATER_RELAY 18 
#define CLK 21          
#define DIO 22          

// --- RELAY LOGIC (Active-High/Low Swap) ---
#define RELAY_ON HIGH
#define RELAY_OFF LOW

DHT dht(DHTPIN, DHTTYPE);
TM1637Display display(CLK, DIO);
WebServer server(80); // Start web server on port 80

// --- GLOBAL VARIABLES ---
float targetTemp = 55.0;
float currentTemp = 0.0;
float currentHumidity = 0.0;
bool heaterState = false; // true = ON, false = OFF
String mode = "auto";     // "auto", "on", "off"
String currentMaterial = "PETG"; // NEW: Track selected material preset

// Multitasking Timers
unsigned long lastSensorRead = 0;
unsigned long lastDisplayChange = 0;
unsigned long bootTime = 0;
bool showTempOnDisplay = true;
bool systemStabilized = false;

// Custom Display characters
const uint8_t H_CHAR[] = { SEG_B | SEG_C | SEG_E | SEG_F | SEG_G }; // H
const uint8_t C_CHAR[] = { SEG_A | SEG_D | SEG_E | SEG_F };         // C

// ==========================================
// HTML & CSS FOR THE WEB DASHBOARD
// ==========================================
const char index_html[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Smart Dry Box</title>
  <style>
    body { font-family: 'Segoe UI', Tahoma, Geneva, Verdana, sans-serif; background-color: #121212; color: #ffffff; text-align: center; margin: 0; padding: 20px; }
    h1 { color: #00adb5; }
    .card-container { display: flex; flex-wrap: wrap; justify-content: center; gap: 20px; margin-top: 20px; }
    .card { background-color: #1e1e1e; border-radius: 15px; padding: 20px; width: 300px; box-shadow: 0 4px 8px rgba(0,0,0,0.3); }
    .value { font-size: 3rem; font-weight: bold; margin: 10px 0; color: #00adb5; }
    .status-on { color: #f44336; font-weight: bold; }
    .status-off { color: #4CAF50; font-weight: bold; }
    button { background-color: #393e46; color: white; border: none; padding: 10px 20px; margin: 5px; border-radius: 5px; font-size: 1rem; cursor: pointer; transition: 0.3s; }
    button:hover { background-color: #00adb5; }
  </style>
</head>
<body>
  <h1>Smart Filament Dry Box</h1>
  
  <div class="card-container">
    <!-- Sensor Data Card -->
    <div class="card">
      <h3>Current Environment</h3>
      <div style="font-size: 1.2rem;">Temperature</div>
      <div class="value" id="tempValue">-- &deg;C</div>
      <div style="font-size: 1.2rem;">Humidity</div>
      <div class="value" id="humValue">-- %</div>
    </div>

    <!-- Controls Card -->
    <div class="card">
      <h3>Thermostat Control</h3>
      <div>Target Temp: <span id="targetValue" style="font-size: 1.5rem; font-weight: bold;">--</span> &deg;C</div>
      <br>
      <button onclick="updateSettings('target', -1)">- 1&deg;C</button>
      <button onclick="updateSettings('target', 1)">+ 1&deg;C</button>
      
      <!-- NEW: Material Preset Dropdown -->
      <hr style="border-color: #333; margin: 20px 0;">
      <div style="margin-bottom: 10px;">Material Preset:</div>
      <select id="materialSelect" onchange="updateSettings('material', this.value)" style="padding: 10px; background-color: #393e46; color: white; border: none; border-radius: 5px; font-size: 1.1rem; cursor: pointer; outline: none;">
        <option value="PLA">PLA (45&deg;C)</option>
        <option value="TPU">TPU (50&deg;C)</option>
        <option value="PETG">PETG (55&deg;C)</option>
      </select>

      <hr style="border-color: #333; margin: 20px 0;">
      
      <div>Heater Status: <span id="heaterStatus">--</span></div>
      <div>Mode: <span id="modeStatus">--</span></div>
      <br>
      <button onclick="updateSettings('mode', 'auto')" id="btn-auto">Auto (Thermostat)</button>
      <button onclick="updateSettings('mode', 'on')" id="btn-on">Force ON</button>
      <button onclick="updateSettings('mode', 'off')" id="btn-off">Force OFF</button>
    </div>
  </div>

  <script>
    setInterval(function() {
      fetch('/data').then(response => response.json()).then(data => {
        document.getElementById('tempValue').innerHTML = data.temp + ' &deg;C';
        document.getElementById('humValue').innerHTML = data.hum + ' %';
        document.getElementById('targetValue').innerText = data.target;
        
        // NEW: Keep dropdown synced with the server
        document.getElementById('materialSelect').value = data.material;
        
        let heaterEl = document.getElementById('heaterStatus');
        if (data.state) {
          heaterEl.innerHTML = '<span class="status-on">HEATING</span>';
        } else {
          heaterEl.innerHTML = '<span class="status-off">IDLE / OFF</span>';
        }
        
        document.getElementById('modeStatus').innerText = data.mode.toUpperCase();
      });
    }, 2000);

    function updateSettings(type, val) {
      fetch('/update?' + type + '=' + val)
        .then(response => response.text())
        .then(text => console.log(text));
    }
  </script>
</body>
</html>
)rawliteral";


// ==========================================
// WEB SERVER ROUTING FUNCTIONS
// ==========================================

void handleRoot() {
  server.send(200, "text/html", index_html);
}

void handleData() {
  String json = "{";
  json += "\"temp\":" + String(currentTemp) + ",";
  json += "\"hum\":" + String(currentHumidity) + ",";
  json += "\"target\":" + String(targetTemp) + ",";
  json += "\"state\":" + String(heaterState ? "true" : "false") + ",";
  json += "\"mode\":\"" + mode + "\",";
  json += "\"material\":\"" + currentMaterial + "\""; // NEW: Send material state to browser
  json += "}";
  server.send(200, "application/json", json);
}

void handleUpdate() {
  if (server.hasArg("target")) {
    float change = server.arg("target").toFloat();
    targetTemp += change;
    currentMaterial = "Custom"; // If manually changed, it's no longer a perfect preset
    if (targetTemp > 65.0) targetTemp = 65.0;
    if (targetTemp < 30.0) targetTemp = 30.0;
  }
  
  if (server.hasArg("mode")) {
    mode = server.arg("mode");
  }

  // NEW: Handle material preset changes
  if (server.hasArg("material")) {
    String mat = server.arg("material");
    currentMaterial = mat;
    if (mat == "PLA") targetTemp = 45.0;
    else if (mat == "TPU") targetTemp = 50.0;
    else if (mat == "PETG") targetTemp = 55.0;
  }
  
  server.send(200, "text/plain", "OK");
  updateThermostat(); // Immediately apply new settings
}

// ==========================================
// HARDWARE CONTROL & SETUP
// ==========================================

void updateThermostat() {
  // Guard clause: Do not allow thermostat actions until safety stabilization time passes
  if (!systemStabilized) {
    digitalWrite(HEATER_RELAY, RELAY_OFF);
    heaterState = false;
    return;
  }

  if (mode == "on") {
    // Manual Override ON (Only allow if under absolute max safety temp)
    if (currentTemp < 70.0) {
      digitalWrite(HEATER_RELAY, RELAY_ON);
      heaterState = true;
    } else {
      digitalWrite(HEATER_RELAY, RELAY_OFF); 
      heaterState = false;
    }
  } 
  else if (mode == "off") {
    // Manual Override OFF
    digitalWrite(HEATER_RELAY, RELAY_OFF);
    heaterState = false;
  } 
  else {
    // Auto Mode (Thermostat Logic)
    if (currentTemp >= targetTemp) {
      digitalWrite(HEATER_RELAY, RELAY_OFF);
      heaterState = false;
    } else if (currentTemp <= (targetTemp - 2.0) && currentTemp < 65.0) {
      digitalWrite(HEATER_RELAY, RELAY_ON);
      heaterState = true;
    }
  }
}

void updatePhysicalDisplay() {
  display.clear();
  if (showTempOnDisplay) {
    // Show Temperature (e.g., "55 C")
    display.showNumberDec((int)currentTemp, false, 2, 0); 
    display.setSegments(C_CHAR, 1, 3);
  } else {
    // Show Humidity (e.g., "H 45")
    display.setSegments(H_CHAR, 1, 0); 
    display.showNumberDec((int)currentHumidity, false, 2, 2); 
  }
}

void setup() {
  Serial.begin(115200);
  dht.begin();
  
  display.setBrightness(5);
  display.clear();
  
  pinMode(HEATER_RELAY, OUTPUT);
  digitalWrite(HEATER_RELAY, RELAY_OFF); // Start OFF for safety

  // --- Show dashes on display while connecting to WiFi ---
  uint8_t loadingDashes[] = { SEG_G, SEG_G, SEG_G, SEG_G };
  display.setSegments(loadingDashes);

  // Connect to Wi-Fi
  Serial.print("Connecting to Wi-Fi: ");
  Serial.println(ssid);
  WiFi.begin(ssid, password);

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println("\nWi-Fi connected!");
  Serial.print(">>> IP ADDRESS TO OPEN DASHBOARD: ");
  Serial.println(WiFi.localIP());

  // --- Display last 2 parts of IP on screen for 3 seconds ---
  IPAddress ip = WiFi.localIP();
  int displayIp = (ip[2] % 100) * 100 + (ip[3] % 100);
  
  display.showNumberDecEx(displayIp, 0b01000000, true, 4, 0); 
  delay(3000); 

  // Define Web Server URLs
  server.on("/", handleRoot);          
  server.on("/data", handleData);      
  server.on("/update", handleUpdate);  

  server.begin();
  Serial.println("HTTP server started");
  
  // Force first display update instantly after Wi-Fi connects
  currentTemp = dht.readTemperature();
  currentHumidity = dht.readHumidity();
  updatePhysicalDisplay();

  bootTime = millis(); // Record the precise time boot-up ended
}

void loop() {
  // Let the web server handle incoming network traffic constantly
  server.handleClient();
  
  unsigned long currentMillis = millis();

  // Safety Warm-up Guard: Force relay off for the first 5 seconds of loop runtime
  if (!systemStabilized && (currentMillis - bootTime >= 5000)) {
    systemStabilized = true;
    Serial.println("System stabilized. Thermostat logic active.");
  }

  // Read Sensor Every 2 Seconds
  if (currentMillis - lastSensorRead >= 2000) {
    lastSensorRead = currentMillis;
    
    float t = dht.readTemperature();
    float h = dht.readHumidity();
    
    if (!isnan(t) && !isnan(h)) {
      currentTemp = t;
      currentHumidity = h;
      updateThermostat(); // Check if we need to click the heater on/off
    }
  }

  // Alternate the Physical 4-Digit Display Every 3 Seconds
  if (currentMillis - lastDisplayChange >= 3000) {
    lastDisplayChange = currentMillis;
    showTempOnDisplay = !showTempOnDisplay;
    updatePhysicalDisplay();
  }
}