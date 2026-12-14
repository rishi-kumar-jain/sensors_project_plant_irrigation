#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <ArduinoJson.h>  // Install ArduinoJson 7 from Library Manager

#define SOIL_PIN 34
#define RELAY_PIN 25

// Most relay modules are active LOW
#define RELAY_ON LOW
#define RELAY_OFF HIGH

// Mobile Hotspot credentials for real-time internet + local control
const char* STA_SSID = "iPhone13mini";
const char* STA_PASS = "99773319";

// Fallback Access Point credentials
const char* AP_SSID = "ESP32_SOIL_MONITOR";
const char* AP_PASS = "12345678";

// OpenAI API configuration (paste your API key inside quotes)
const char* OPENAI_API_KEY = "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";
const char* OPENAI_MODEL = "gpt-6-luna";

// Calibration & thresholds (also adjustable live from the webpage)
int DRY_VALUE = 3000;
int WET_VALUE = 1200;
int MOTOR_ON_THRESHOLD = 30;
int MOTOR_OFF_THRESHOLD = 60;

// Safety auto-cutoff in seconds (prevents motor dry-run / overflow)
const unsigned long MAX_PUMP_RUNTIME_SEC = 60;

WebServer server(80);

bool systemEnabled = true;   // Whole system ON/OFF state
int soilValue = 0;
int moisture = 0;
String soilStatus = "MODERATE";
bool motorStatus = false;
bool autoMode = true;
bool safetyLocked = false;

unsigned long targetPumpDurationSec = 0;
bool timedRunActive = false;

unsigned long motorStartMillis = 0;
unsigned long lastSensorReadMillis = 0;
unsigned long lastSerialPrintMillis = 0;

void addCorsHeaders() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "*");
}

String escapeJson(const String& s) {
  String out = "";
  out.reserve(s.length() + 16);
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out += c;
  }
  return out;
}

void setMotor(bool turnOn) {
  if (!systemEnabled) {
    turnOn = false;
  }
  if (turnOn && !motorStatus) {
    motorStartMillis = millis();
  }
  motorStatus = turnOn;
  digitalWrite(RELAY_PIN, turnOn ? RELAY_ON : RELAY_OFF);
  if (!turnOn) {
    timedRunActive = false;
    targetPumpDurationSec = 0;
  }
}

void setSystemEnabled(bool enabled) {
  systemEnabled = enabled;
  if (!systemEnabled) {
    setMotor(false);
    Serial.println("SYSTEM STATE: OFF (Standby)");
  } else {
    safetyLocked = false;
    Serial.println("SYSTEM STATE: ON (Active)");
  }
}

void updateSystem() {
  if (!systemEnabled) {
    setMotor(false);
    return;
  }

  // Fast 5-sample ADC read with minimal delay to keep HTTP server responsive
  long total = 0;
  for (int i = 0; i < 5; i++) {
    total += analogRead(SOIL_PIN);
    delay(2);
  }
  int newRaw = total / 5;

  // Light smoothing filter to prevent single-sample spikes from tripping thresholds
  soilValue = (soilValue == 0) ? newRaw : ((soilValue * 2 + newRaw) / 3);

  moisture = map(soilValue, DRY_VALUE, WET_VALUE, 0, 100);
  moisture = constrain(moisture, 0, 100);

  if (moisture <= MOTOR_ON_THRESHOLD) {
    soilStatus = "DRY";
  } else if (moisture >= MOTOR_OFF_THRESHOLD) {
    soilStatus = "WET";
  } else {
    soilStatus = "MODERATE";
  }

  // Timed pump completion check
  if (motorStatus && timedRunActive) {
    if (millis() - motorStartMillis >= targetPumpDurationSec * 1000UL) {
      setMotor(false);
      Serial.println("TIMED RUN COMPLETED: Pump turned OFF.");
    }
  }

  // Hard safety cutoff check
  if (motorStatus && (millis() - motorStartMillis >= MAX_PUMP_RUNTIME_SEC * 1000UL)) {
    setMotor(false);
    autoMode = false;
    safetyLocked = true;
    Serial.println("SAFETY CUTOFF: Max pump runtime reached! Switched to MANUAL OFF.");
  }

  // Automatic hysteresis control (when not running a specific timed burst)
  if (autoMode && !safetyLocked && !timedRunActive) {
    if (!motorStatus && moisture <= MOTOR_ON_THRESHOLD) {
      setMotor(true);
    } else if (motorStatus && moisture >= MOTOR_OFF_THRESHOLD) {
      setMotor(false);
    }
  }
}

const char webpage[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="UTF-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1.0" />
  <title>ESP32 Smart Irrigation</title>
  <style>
    :root {
      --bg: #0f172a;
      --card: #1e293b;
      --border: #334155;
      --text: #f8fafc;
      --muted: #94a3b8;
      --green: #22c55e;
      --red: #ef4444;
      --amber: #f59e0b;
      --blue: #38bdf8;
      --purple: #8b5cf6;
    }
    * { box-sizing: border-box; }
    body {
      margin: 0;
      font-family: system-ui, -apple-system, sans-serif;
      background: var(--bg);
      color: var(--text);
      padding: 16px;
    }
    .wrap {
      max-width: 440px;
      margin: 0 auto;
    }
    .header {
      text-align: center;
      margin-bottom: 16px;
    }
    .header h1 {
      font-size: 1.4rem;
      margin: 0 0 4px;
    }
    .conn {
      font-size: 0.85rem;
      color: var(--green);
    }
    .card {
      background: var(--card);
      border: 1px solid var(--border);
      border-radius: 16px;
      padding: 18px;
      margin-bottom: 14px;
    }
    .card h2 {
      font-size: 0.95rem;
      text-transform: uppercase;
      letter-spacing: 0.05em;
      color: var(--muted);
      margin: 0 0 12px;
    }
    .sys-row {
      display: flex;
      justify-content: space-between;
      align-items: center;
      gap: 10px;
    }
    .sys-badge {
      font-size: 1.15rem;
      font-weight: 800;
    }
    .gauge-row {
      display: flex;
      align-items: center;
      justify-content: space-between;
      gap: 16px;
    }
    .big-num {
      font-size: 3rem;
      font-weight: 800;
      line-height: 1;
    }
    .badge {
      display: inline-block;
      padding: 6px 14px;
      border-radius: 999px;
      font-weight: 700;
      font-size: 0.9rem;
      background: #334155;
    }
    .bar-bg {
      height: 14px;
      background: #0f172a;
      border-radius: 999px;
      overflow: hidden;
      margin: 14px 0 8px;
    }
    .bar-fill {
      height: 100%;
      width: 0%;
      background: var(--blue);
      transition: width 0.3s ease, background 0.3s ease;
    }
    .meta {
      display: flex;
      justify-content: space-between;
      font-size: 0.85rem;
      color: var(--muted);
    }
    .motor-top {
      display: flex;
      justify-content: space-between;
      align-items: center;
      margin-bottom: 12px;
    }
    .motor-state {
      font-size: 1.5rem;
      font-weight: 800;
    }
    .btn-row {
      display: grid;
      grid-template-columns: repeat(3, 1fr);
      gap: 8px;
    }
    .btn-row-2 {
      display: grid;
      grid-template-columns: repeat(2, 1fr);
      gap: 8px;
    }
    button, .cam-btn {
      display: block;
      width: 100%;
      text-align: center;
      border: none;
      border-radius: 10px;
      padding: 11px 8px;
      font-weight: 700;
      font-size: 0.9rem;
      cursor: pointer;
      color: #fff;
      transition: opacity 0.15s;
    }
    button:active { opacity: 0.8; }
    .on { background: #16a34a; }
    .off { background: #dc2626; }
    .auto { background: #0284c7; }
    .sec { background: #334155; }
    .cam-btn { background: var(--purple); }
    .slider-box { margin-bottom: 12px; }
    .slider-head {
      display: flex;
      justify-content: space-between;
      font-size: 0.9rem;
      margin-bottom: 4px;
    }
    input[type="range"] {
      width: 100%;
      accent-color: var(--blue);
    }
    .alert {
      background: #7f1d1d;
      border: 1px solid #ef4444;
      color: #fecaca;
      padding: 10px 12px;
      border-radius: 10px;
      font-size: 0.85rem;
      margin-bottom: 12px;
      display: none;
    }
    .standby-note {
      background: #334155;
      color: #e2e8f0;
      padding: 8px 12px;
      border-radius: 10px;
      font-size: 0.82rem;
      margin-top: 10px;
      display: none;
    }
    img#preview {
      width: 100%;
      max-height: 190px;
      object-fit: cover;
      border-radius: 10px;
      margin-top: 10px;
      display: none;
    }
    .plant-box {
      margin-top: 10px;
      padding: 12px;
      border-radius: 10px;
      background: #0f172a;
      border: 1px solid var(--border);
      display: none;
      font-size: 0.86rem;
      line-height: 1.45;
    }
    .fact-box {
      margin-top: 8px;
      padding: 8px 10px;
      border-radius: 8px;
      background: #172554;
      color: #bae6fd;
      font-size: 0.82rem;
    }
  </style>
</head>
<body>
  <div class="wrap">
    <div class="header">
      <h1>Smart Irrigation Control</h1>
      <div class="conn" id="conn">● Connecting...</div>
    </div>

    <div class="card">
      <h2>Master System Power</h2>
      <div class="sys-row">
        <div>
          <div class="sys-badge" id="sysState">ACTIVE</div>
          <div style="font-size:0.8rem;color:var(--muted)">Dashboard stays reachable in OFF/Standby</div>
        </div>
        <div class="btn-row-2" style="width: 170px;">
          <button class="on" onclick="cmd('/system?enabled=true')">Sys ON</button>
          <button class="off" onclick="cmd('/system?enabled=false')">Sys OFF</button>
        </div>
      </div>
      <div class="standby-note" id="standbyNote">
        System is in OFF (Standby) mode. Pump is forced OFF and sensor polling is paused.
      </div>
    </div>

    <div class="alert" id="safetyAlert">
      Safety cutoff triggered (max runtime exceeded). Click Auto Mode or Pump ON to resume.
    </div>

    <div class="card">
      <h2>Soil Moisture</h2>
      <div class="gauge-row">
        <div class="big-num" id="moisture">--%</div>
        <div class="badge" id="status">--</div>
      </div>
      <div class="bar-bg"><div class="bar-fill" id="bar"></div></div>
      <div class="meta">
        <span>Raw ADC: <strong id="raw">--</strong></span>
        <span>Cal: <span id="calRange">3000 / 1200</span></span>
      </div>
    </div>

    <div class="card">
      <h2>Plant AI & Dynamic Watering</h2>
      <label class="cam-btn" for="photoInput">Capture / Pick Plant Photo</label>
      <input type="file" id="photoInput" accept="image/*" capture="environment" style="display:none" onchange="handlePhoto(event)" />
      <canvas id="canvas" style="display:none"></canvas>
      <img id="preview" alt="Plant preview" />
      <div id="aiStatus" style="font-size:0.8rem;color:var(--blue);margin-top:8px;"></div>

      <div class="plant-box" id="plantBox">
        <div><strong>Plant:</strong> <span id="pName">--</span></div>
        <div><strong>Dynamic Thresholds:</strong> ON &le; <span id="pOn">--</span>% | OFF &ge; <span id="pOff">--</span>%</div>
        <div><strong>Suggested Pump:</strong> <span id="pSec">--</span> sec</div>
        <div style="margin-top:6px;"><strong>Care:</strong> <span id="pCare">--</span></div>
        <div class="fact-box"><strong>Fact:</strong> <span id="pFact">--</span></div>
        <div class="btn-row-2" style="margin-top:10px;">
          <button class="auto" onclick="applyAiThresholds()">Apply Thresholds</button>
          <button class="on" onclick="runAiPump()">Run Pump (<span id="btnSec">0</span>s)</button>
        </div>
      </div>
    </div>

    <div class="card">
      <h2>Water Pump</h2>
      <div class="motor-top">
        <div>
          <div class="motor-state" id="motor">OFF</div>
          <div style="font-size:0.85rem;color:var(--muted)">
            Mode: <strong id="mode">AUTO</strong> • Run: <strong id="runtime">0s</strong>
          </div>
        </div>
      </div>
      <div class="btn-row">
        <button class="on" onclick="cmd('/motor?state=on')">Pump ON</button>
        <button class="off" onclick="cmd('/motor?state=off')">Pump OFF</button>
        <button class="auto" onclick="cmd('/motor?state=auto')">Auto Mode</button>
      </div>
    </div>

    <div class="card">
      <h2>Auto Thresholds</h2>
      <div class="slider-box">
        <div class="slider-head">
          <span>Turn Motor ON below</span>
          <strong><span id="onVal">30</span>%</strong>
        </div>
        <input type="range" min="5" max="85" value="30" id="onSlider"
               oninput="document.getElementById('onVal').textContent=this.value"
               onchange="saveThresholds()" />
      </div>
      <div class="slider-box" style="margin-bottom:0">
        <div class="slider-head">
          <span>Turn Motor OFF above</span>
          <strong><span id="offVal">60</span>%</strong>
        </div>
        <input type="range" min="15" max="95" value="60" id="offSlider"
               oninput="document.getElementById('offVal').textContent=this.value"
               onchange="saveThresholds()" />
      </div>
    </div>

    <div class="card">
      <h2>Live Sensor Calibration</h2>
      <p style="font-size:0.82rem;color:var(--muted);margin:0 0 10px">
        Hold probe in dry air or wet soil and tap to calibrate instantly:
      </p>
      <div class="btn-row-2">
        <button class="sec" onclick="cmd('/calibrate?type=dry')">Set Current = DRY</button>
        <button class="sec" onclick="cmd('/calibrate?type=wet')">Set Current = WET</button>
      </div>
    </div>
  </div>

  <script>
    let editingSliders = false;
    let latestMoisture = 50;
    let aiPlan = { on_threshold: 30, off_threshold: 60, pump_sec: 0 };

    function fileToBase64Jpeg(file, maxSide = 224) {
      return new Promise((resolve, reject) => {
        const img = new Image();
        img.onload = () => {
          const scale = Math.min(1, maxSide / Math.max(img.width, img.height));
          const w = Math.max(1, Math.round(img.width * scale));
          const h = Math.max(1, Math.round(img.height * scale));
          const c = document.getElementById('canvas');
          c.width = w;
          c.height = h;
          const ctx = c.getContext('2d');
          ctx.drawImage(img, 0, 0, w, h);
          const dataUrl = c.toDataURL('image/jpeg', 0.45);
          resolve({ previewUrl: dataUrl, base64: dataUrl.split(',')[1] });
        };
        img.onerror = reject;
        const reader = new FileReader();
        reader.onload = e => { img.src = e.target.result; };
        reader.readAsDataURL(file);
      });
    }

    async function handlePhoto(ev) {
      const file = ev.target.files[0];
      if (!file) return;

      const { previewUrl, base64 } = await fileToBase64Jpeg(file);
      const prev = document.getElementById('preview');
      prev.src = previewUrl;
      prev.style.display = 'block';
      document.getElementById('plantBox').style.display = 'none';
      document.getElementById('aiStatus').textContent = 'Analyzing plant via OpenAI...';

      try {
        const res = await fetch('/analyze', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            moisture: latestMoisture,
            imageBase64: base64
          })
        });

        const parsed = await res.json();
        if (!res.ok || parsed.error) {
          throw new Error(parsed.error || `HTTP ${res.status}`);
        }

        aiPlan = {
          on_threshold: Number(parsed.on_threshold) || 30,
          off_threshold: Number(parsed.off_threshold) || 60,
          pump_sec: Math.min(20, Math.max(0, Number(parsed.pump_sec) || 0))
        };

        document.getElementById('pName').textContent = parsed.plant_name || 'Unknown Plant';
        document.getElementById('pOn').textContent = aiPlan.on_threshold;
        document.getElementById('pOff').textContent = aiPlan.off_threshold;
        document.getElementById('pSec').textContent = aiPlan.pump_sec;
        document.getElementById('btnSec').textContent = aiPlan.pump_sec;
        document.getElementById('pCare').textContent = parsed.care_tip || '';
        document.getElementById('pFact').textContent = parsed.interesting_fact || '';
        document.getElementById('plantBox').style.display = 'block';
        document.getElementById('aiStatus').textContent = 'Analysis complete.';
      } catch (e) {
        document.getElementById('aiStatus').textContent = 'Vision error: ' + e.message;
      }
    }

    async function applyAiThresholds() {
      await cmd(`/thresholds?on=${aiPlan.on_threshold}&off=${aiPlan.off_threshold}`);
    }

    async function runAiPump() {
      if (aiPlan.pump_sec <= 0) return;
      await cmd(`/run-for?sec=${aiPlan.pump_sec}`);
    }

    async function refresh() {
      try {
        const res = await fetch('/data');
        const d = await res.json();
        latestMoisture = d.moisture;

        const sysEl = document.getElementById('sysState');
        sysEl.textContent = d.systemEnabled ? 'SYSTEM ON' : 'SYSTEM OFF';
        sysEl.style.color = d.systemEnabled ? '#22c55e' : '#ef4444';
        document.getElementById('standbyNote').style.display = d.systemEnabled ? 'none' : 'block';

        document.getElementById('moisture').textContent = d.systemEnabled ? (d.moisture + '%') : '--%';
        document.getElementById('raw').textContent = d.systemEnabled ? d.raw : '--';
        document.getElementById('calRange').textContent = d.dryVal + ' / ' + d.wetVal;

        const bar = document.getElementById('bar');
        const st = document.getElementById('status');
        if (d.systemEnabled) {
          bar.style.width = d.moisture + '%';
          st.textContent = d.status;
          if (d.status === 'DRY') {
            bar.style.background = '#ef4444';
            st.style.background = '#7f1d1d';
          } else if (d.status === 'WET') {
            bar.style.background = '#22c55e';
            st.style.background = '#14532d';
          } else {
            bar.style.background = '#f59e0b';
            st.style.background = '#78350f';
          }
        } else {
          bar.style.width = '0%';
          st.textContent = 'STANDBY';
          st.style.background = '#334155';
        }

        const mEl = document.getElementById('motor');
        mEl.textContent = d.motor ? 'ON' : 'OFF';
        mEl.style.color = d.motor ? '#22c55e' : '#ef4444';

        document.getElementById('mode').textContent = d.auto ? 'AUTO' : 'MANUAL';
        document.getElementById('runtime').textContent = d.runtime + 's';
        document.getElementById('safetyAlert').style.display = d.safety ? 'block' : 'none';

        if (!editingSliders) {
          document.getElementById('onSlider').value = d.onThresh;
          document.getElementById('onVal').textContent = d.onThresh;
          document.getElementById('offSlider').value = d.offThresh;
          document.getElementById('offVal').textContent = d.offThresh;
        }

        const conn = document.getElementById('conn');
        conn.textContent = '● Connected (' + window.location.hostname + ')';
        conn.style.color = '#22c55e';
      } catch (e) {
        const conn = document.getElementById('conn');
        conn.textContent = '● Connection Lost';
        conn.style.color = '#ef4444';
      }
    }

    async function cmd(url) {
      await fetch(url);
      refresh();
    }

    async function saveThresholds() {
      editingSliders = true;
      let onV = parseInt(document.getElementById('onSlider').value);
      let offV = parseInt(document.getElementById('offSlider').value);
      if (offV <= onV + 5) {
        offV = Math.min(95, onV + 5);
        document.getElementById('offSlider').value = offV;
        document.getElementById('offVal').textContent = offV;
      }
      await fetch(`/thresholds?on=${onV}&off=${offV}`);
      editingSliders = false;
      refresh();
    }

    setInterval(refresh, 1500);
    refresh();
  </script>
</body>
</html>
)rawliteral";

void handleAnalyze() {
  addCorsHeaders();

  String apiKey = String(OPENAI_API_KEY);
  apiKey.trim();
  if (apiKey.length() == 0) {
    server.send(400, "application/json", "{\"error\":\"Paste your OpenAI API key in OPENAI_API_KEY\"}");
    return;
  }

  if (!server.hasArg("plain")) {
    server.send(400, "application/json", "{\"error\":\"Missing request body\"}");
    return;
  }

  String body = server.arg("plain");
  JsonDocument reqDoc;
  if (deserializeJson(reqDoc, body)) {
    server.send(400, "application/json", "{\"error\":\"Invalid JSON body\"}");
    return;
  }

  int curMoisture = reqDoc["moisture"] | moisture;
  String b64 = String(reqDoc["imageBase64"] | "");
  reqDoc.clear();

  if (b64.length() == 0) {
    server.send(400, "application/json", "{\"error\":\"Missing imageBase64\"}");
    return;
  }

  Serial.print("Free Heap before OpenAI call: ");
  Serial.println(ESP.getFreeHeap());

  String promptText = "Identify the plant in this photo. Current soil moisture is " + String(curMoisture) +
                      "%. Return ONLY valid JSON with keys: plant_name (string), on_threshold (int 10-65), "
                      "off_threshold (int 25-90, >= on_threshold+10), pump_sec (int 0-20), "
                      "care_tip (short 1-sentence tip), interesting_fact (short 1-2 sentence fact). No markdown.";

  String payload = "";
  payload.reserve(b64.length() + 550);
  payload += "{\"model\":\"";
  payload += escapeJson(String(OPENAI_MODEL));
  payload += "\",\"input\":[{\"role\":\"user\",\"content\":[";
  payload += "{\"type\":\"input_text\",\"text\":\"";
  payload += escapeJson(promptText);
  payload += "\"},";
  payload += "{\"type\":\"input_image\",\"image_url\":\"data:image/jpeg;base64,";
  payload += b64;
  payload += "\"}";
  payload += "]}],\"max_output_tokens\":450,\"text\":{\"format\":{\"type\":\"json_object\"}}}";

  const char* url = "https://api.openai.com/v1/responses";
  int httpCode = -1;
  String respText = "";
  String errStr = "";

  for (int attempt = 1; attempt <= 2; attempt++) {
    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(25000);

    HTTPClient https;
    https.setTimeout(25000);
    https.setReuse(false);

    if (!https.begin(client, url)) {
      errStr = "Failed to connect to api.openai.com";
      delay(400);
      continue;
    }

    https.addHeader("Content-Type", "application/json");
    https.addHeader("Authorization", "Bearer " + apiKey);

    httpCode = https.POST(payload);
    if (httpCode > 0) {
      respText = https.getString();
      https.end();
      break;
    } else {
      errStr = https.errorToString(httpCode);
      https.end();
      Serial.println("OpenAI attempt " + String(attempt) + " failed: " + errStr);
      delay(500);
    }
  }

  Serial.print("OpenAI HTTP Status: ");
  Serial.println(httpCode);
  Serial.print("Free Heap after OpenAI call: ");
  Serial.println(ESP.getFreeHeap());

  if (httpCode <= 0) {
    server.send(502, "application/json", "{\"error\":\"" + escapeJson("Connection failed (" + errStr + ")") + "\"}");
    return;
  }

  if (httpCode < 200 || httpCode >= 300) {
    JsonDocument errDoc;
    String apiErr = respText;
    if (!deserializeJson(errDoc, respText) && errDoc["error"]["message"].is<const char*>()) {
      apiErr = String(errDoc["error"]["message"].as<const char*>());
    }
    server.send(httpCode, "application/json", "{\"error\":\"" + escapeJson("HTTP " + String(httpCode) + " - " + apiErr) + "\"}");
    return;
  }

  JsonDocument responseDoc;
  DeserializationError responseParseError = deserializeJson(responseDoc, respText);
  if (responseParseError) {
    String msg = String("Could not parse OpenAI response JSON: ") + responseParseError.c_str();
    server.send(502, "application/json", "{\"error\":\"" + escapeJson(msg) + "\"}");
    return;
  }

  String rawText = "";
  JsonArray outputItems = responseDoc["output"].as<JsonArray>();
  for (JsonObject item : outputItems) {
    if (String(item["type"] | "") != "message") continue;
    JsonArray contentItems = item["content"].as<JsonArray>();
    for (JsonObject content : contentItems) {
      if (String(content["type"] | "") == "output_text") {
        rawText = String(content["text"] | "");
        break;
      }
      if (String(content["type"] | "") == "refusal") {
        String refusal = String(content["refusal"] | "The model refused the request.");
        server.send(502, "application/json", "{\"error\":\"" + escapeJson(refusal) + "\"}");
        return;
      }
    }
    if (rawText.length() > 0) break;
  }

  if (rawText.length() == 0) {
    String status = String(responseDoc["status"] | "unknown");
    String reason = String(responseDoc["incomplete_details"]["reason"] | "none");
    String msg = "No output_text returned. status=" + status + ", reason=" + reason;
    server.send(502, "application/json", "{\"error\":\"" + escapeJson(msg) + "\"}");
    return;
  }

  JsonDocument resultDoc;
  DeserializationError resultParseError = deserializeJson(resultDoc, rawText);
  if (resultParseError) {
    String msg = String("Model output was not valid JSON: ") + resultParseError.c_str();
    server.send(502, "application/json", "{\"error\":\"" + escapeJson(msg) + "\"}");
    return;
  }

  String plantName = String(resultDoc["plant_name"] | "Unknown Plant");
  int onT = constrain(resultDoc["on_threshold"] | 30, 10, 65);
  int offT = constrain(resultDoc["off_threshold"] | 60, onT + 10, 90);
  int pSec = constrain(resultDoc["pump_sec"] | 0, 0, 20);
  String careTip = String(resultDoc["care_tip"] | "");
  String fact = String(resultDoc["interesting_fact"] | "");

  String outJson = "{";
  outJson += "\"plant_name\":\"" + escapeJson(plantName) + "\",";
  outJson += "\"on_threshold\":" + String(onT) + ",";
  outJson += "\"off_threshold\":" + String(offT) + ",";
  outJson += "\"pump_sec\":" + String(pSec) + ",";
  outJson += "\"care_tip\":\"" + escapeJson(careTip) + "\",";
  outJson += "\"interesting_fact\":\"" + escapeJson(fact) + "\"";
  outJson += "}";

  server.send(200, "application/json", outJson);
}

void setup() {
  Serial.begin(115200);

  pinMode(SOIL_PIN, INPUT);
  pinMode(RELAY_PIN, OUTPUT);

  analogReadResolution(12);
  analogSetPinAttenuation(SOIL_PIN, ADC_11db);

  // Motor OFF at startup
  setMotor(false);

  Serial.println("AUTOMATIC IRRIGATION SYSTEM");
  Serial.println("System Started");

  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  WiFi.begin(STA_SSID, STA_PASS);

  Serial.print("Connecting to hotspot: ");
  Serial.println(STA_SSID);

  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startAttempt < 12000) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Hotspot IP: http://");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("Hotspot not connected yet; AP fallback active.");
  }

  WiFi.softAP(AP_SSID, AP_PASS);
  Serial.print("Fallback AP IP: http://");
  Serial.println(WiFi.softAPIP());

  server.on("/", []() {
    addCorsHeaders();
    server.send_P(200, "text/html", webpage);
  });

  server.on("/analyze", HTTP_OPTIONS, []() {
    addCorsHeaders();
    server.send(204, "text/plain", "");
  });

  server.on("/analyze", HTTP_POST, handleAnalyze);

  server.on("/data", []() {
    addCorsHeaders();
    unsigned long runSec = motorStatus ? (millis() - motorStartMillis) / 1000UL : 0;
    String json = "{";
    json += "\"systemEnabled\":" + String(systemEnabled ? "true" : "false") + ",";
    json += "\"raw\":" + String(soilValue) + ",";
    json += "\"moisture\":" + String(moisture) + ",";
    json += "\"status\":\"" + soilStatus + "\",";
    json += "\"motor\":" + String(motorStatus ? "true" : "false") + ",";
    json += "\"auto\":" + String(autoMode ? "true" : "false") + ",";
    json += "\"runtime\":" + String(runSec) + ",";
    json += "\"safety\":" + String(safetyLocked ? "true" : "false") + ",";
    json += "\"onThresh\":" + String(MOTOR_ON_THRESHOLD) + ",";
    json += "\"offThresh\":" + String(MOTOR_OFF_THRESHOLD) + ",";
    json += "\"dryVal\":" + String(DRY_VALUE) + ",";
    json += "\"wetVal\":" + String(WET_VALUE);
    json += "}";
    server.send(200, "application/json", json);
  });

  server.on("/system", []() {
    addCorsHeaders();
    if (server.hasArg("enabled")) {
      String val = server.arg("enabled");
      setSystemEnabled(val == "true" || val == "1");
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/motor", []() {
    addCorsHeaders();
    if (server.hasArg("state")) {
      String state = server.arg("state");
      safetyLocked = false;
      if (state == "on") {
        if (!systemEnabled) setSystemEnabled(true);
        autoMode = false;
        setMotor(true);
      } else if (state == "off") {
        autoMode = false;
        setMotor(false);
      } else if (state == "auto") {
        if (!systemEnabled) setSystemEnabled(true);
        autoMode = true;
        updateSystem();
      }
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/run-for", []() {
    addCorsHeaders();
    if (server.hasArg("sec")) {
      unsigned long sec = server.arg("sec").toInt();
      if (sec > MAX_PUMP_RUNTIME_SEC) sec = MAX_PUMP_RUNTIME_SEC;
      if (!systemEnabled) setSystemEnabled(true);
      safetyLocked = false;
      autoMode = false;
      if (sec > 0) {
        targetPumpDurationSec = sec;
        timedRunActive = true;
        setMotor(true);
      } else {
        setMotor(false);
      }
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/thresholds", []() {
    addCorsHeaders();
    if (server.hasArg("on") && server.hasArg("off")) {
      int newOn = constrain(server.arg("on").toInt(), 5, 85);
      int newOff = constrain(server.arg("off").toInt(), newOn + 5, 95);
      MOTOR_ON_THRESHOLD = newOn;
      MOTOR_OFF_THRESHOLD = newOff;
      updateSystem();
    }
    server.send(200, "text/plain", "OK");
  });

  server.on("/calibrate", []() {
    addCorsHeaders();
    if (server.hasArg("type")) {
      String t = server.arg("type");
      if (t == "dry" && soilValue > WET_VALUE + 100) {
        DRY_VALUE = soilValue;
      } else if (t == "wet" && soilValue < DRY_VALUE - 100) {
        WET_VALUE = soilValue;
      }
      updateSystem();
    }
    server.send(200, "text/plain", "OK");
  });

  server.begin();
}

void loop() {
  server.handleClient();

  unsigned long now = millis();

  if (now - lastSensorReadMillis >= 500) {
    lastSensorReadMillis = now;
    updateSystem();
  }

  if (now - lastSerialPrintMillis >= 2000) {
    lastSerialPrintMillis = now;
    Serial.println("--------------------------");
    Serial.print("System: ");
    Serial.println(systemEnabled ? "ON" : "OFF");
    Serial.print("IP: ");
    Serial.println(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : WiFi.softAPIP().toString());
    Serial.print("Raw Sensor Value: ");
    Serial.println(soilValue);
    Serial.print("Soil Moisture: ");
    Serial.print(moisture);
    Serial.println("%");
    Serial.print("Soil Status: ");
    Serial.println(soilStatus);
    Serial.print("Motor Status: ");
    Serial.println(motorStatus ? "ON" : "OFF");
    Serial.print("Mode: ");
    Serial.println(autoMode ? "AUTO" : "MANUAL");
  }
}