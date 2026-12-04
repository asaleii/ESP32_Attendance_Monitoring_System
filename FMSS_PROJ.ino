#include <WiFi.h>
#include <DNSServer.h>
#include <WebServer.h>
#include <LittleFS.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// ========================================================
// DISPLAY CONFIGURATION (6-Pin SPI SSD1306)
// ========================================================
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64

#define OLED_MOSI  23  // D1 / MOSI
#define OLED_CLK   18  // D0 / SCK / CLK
#define OLED_DC     2  // DC
#define OLED_RESET  4  // RES / RST
#define OLED_CS    -1  // Tied to GND on 6-pin boards

// Software SPI constructor (bit-banged) so GPIO 19 is never claimed by hardware SPI MISO
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT,
                         OLED_MOSI, OLED_CLK, OLED_DC, OLED_RESET, OLED_CS);

// ========================================================
// BATTERY & ADC SENSOR CONFIGURATION (ADC1 - Safe with Wi-Fi)
// ========================================================
#define BATTERY_PIN 34 // GPIO 34 (ADC1)

const float DIVIDER_RATIO = 2.049892964f; // Calibrated ratio
const float BATTERY_MAX_V = 4.20f;        // 100% full
const float BATTERY_MIN_V = 3.20f;        // 0% empty

float batteryVoltage = 0.0f;
int   batteryPercent = 0;

// ========================================================
// ULTRASONIC SENSOR CONFIGURATION
// ========================================================
#define TRIG_PIN 19    // Direct wire to sensor TRIG
#define ECHO_PIN 21    // Direct (if 3.3V) or via divider (if 5V)

#define MAX_DISTANCE_CM 400
#define SAMPLES 5

// ========================================================
// SLEEP & PROXIMITY CONFIGURATION
// ========================================================
#define IDLE_TIMEOUT_MS          120000ULL // 2 minutes of inactivity before sleep
#define SLEEP_POLL_INTERVAL_S         1ULL // Sleep for 1 seconds between ultrasonic pings
#define DETECTION_DISTANCE_CM          45  // Wake up fully if someone is within 45 cm

// Preserved across reset in RTC Fast Memory
RTC_DATA_ATTR int totalAttendees = 0;
RTC_DATA_ATTR char lastAttendeeRTC[32] = "None";

// ========================================================
// NETWORK & ADMIN SETTINGS
// ========================================================
const char* ssid = "Class Attendance";
const byte DNS_PORT = 53;
const String ADMIN_PASS = "1234";

const unsigned long ADMIN_SESSION_MS = 600000UL; // Admin session lasts 10 min after last action
const int           MAX_LOGIN_FAILS  = 5;        // Wrong passwords before a lockout
const unsigned long LOGIN_LOCK_MS    = 30000UL;  // Lockout length (30 s)

DNSServer dnsServer;
WebServer server(80);

// ========================================================
// RUNTIME VARIABLES & ANIMATION STATE
// ========================================================
String submittedIPs = "";
unsigned long lastDisplayRefresh = 0;
unsigned long lastActivityTime = 0;
const unsigned long DISPLAY_INTERVAL = 80; // Fast tick for smooth face animation

// Admin session state (RAM only; cleared on reboot)
String adminToken = "";
unsigned long adminExpiry = 0;
int loginFails = 0;
unsigned long loginLockUntil = 0;

enum FaceState { FACE_IDLE, FACE_BLINK, FACE_LOOK_SIDE };
FaceState currentFaceState = FACE_IDLE;
unsigned long stateChangeTimer = 0;
unsigned long nextActionDelay = 2500;
int eyeShiftX = 0;

// ========================================================
// 24x24 PIXEL-ART BITMAP: SLEEPING FACE (-.-)
// ========================================================
const unsigned char PROGMEM sleep_face_bmp[] = {
  0x00, 0x00, 0x00,
  0x07, 0xfc, 0x00,
  0x1f, 0xff, 0x00,
  0x3c, 0x07, 0x80,
  0x78, 0x03, 0xc0,
  0x70, 0x01, 0xc0,
  0xe0, 0x00, 0xe0,
  0xe0, 0x00, 0xe0,
  0xe3, 0x83, 0x80,
  0xe3, 0x83, 0x80,
  0xe0, 0x00, 0xe0,
  0xe0, 0x00, 0xe0,
  0xe0, 0x18, 0x00,
  0xe0, 0x00, 0xe0,
  0xe0, 0x7e, 0x00,
  0xe0, 0x7e, 0x00,
  0x70, 0x01, 0xc0,
  0x78, 0x03, 0xc0,
  0x3c, 0x07, 0x80,
  0x1f, 0xff, 0x00,
  0x07, 0xfc, 0x00,
  0x00, 0x00, 0x00,
  0x00, 0x00, 0x00,
  0x00, 0x00, 0x00
};

// ========================================================
// WEB PAGES
// ========================================================
const char PAGE_HEAD[] PROGMEM = R"rawliteral(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Class sign-in</title>
<style>
*{box-sizing:border-box}
html{-webkit-text-size-adjust:100%}
body{margin:0;background:#eef1f4;color:#11263c;font:17px/1.5 -apple-system,"Segoe UI",Roboto,"Helvetica Neue",Arial,sans-serif}
.bar{height:10px;background:#0b6e4f}
main{max-width:420px;margin:0 auto;padding:30px 22px 56px}
h1{font-size:34px;line-height:1.1;letter-spacing:-.02em;font-weight:800;margin:0 0 10px}
p{margin:0 0 22px}
.sub{color:#4a6076}
label{display:block;font-weight:600;margin-bottom:8px}
input[type=text],input[type=password],textarea{width:100%;font:inherit;font-size:18px;padding:12px;border:2px solid #11263c;border-radius:4px;background:#fff;color:inherit}
input:focus,input:focus-visible,.btn:focus-visible,summary:focus-visible,textarea:focus{outline:3px solid #11263c;outline-offset:2px}
.btn{display:block;width:100%;margin-top:14px;padding:15px 16px;font:inherit;font-weight:700;font-size:18px;text-align:center;text-decoration:none;color:#fff;background:#0b6e4f;border:2px solid #0b6e4f;border-radius:4px;cursor:pointer}
.btn:active{transform:translateY(1px)}
.btn.alt{background:transparent;color:#11263c;border-color:#11263c}
.btn.blue{background:#1d63b8;border-color:#1d63b8;color:#fff}
.btn.warn{background:transparent;color:#b42318;border-color:#b42318}
details{margin-top:48px;border-top:2px solid #11263c;padding-top:14px}
summary{font-weight:600;cursor:pointer}
details form{margin-top:16px}
.mark{width:56px;height:56px;border-radius:50%;background:#0b6e4f;margin-bottom:20px;display:flex;align-items:center;justify-content:center}
.mark.bad{background:#b42318}
.count{font-size:88px;line-height:1;font-weight:800;letter-spacing:-.03em;margin:6px 0 2px}
.panel{background:#fff;border:2px solid #11263c;border-radius:6px;padding:16px;margin:20px 0}
</style></head><body><div class="bar"></div><main>
)rawliteral";

const char PAGE_FOOT[] PROGMEM = "</main></body></html>";

const char MARK_OK[] PROGMEM =
  "<div class=\"mark\"><svg width=\"30\" height=\"30\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"#fff\" "
  "stroke-width=\"3\" stroke-linecap=\"round\" stroke-linejoin=\"round\"><path d=\"M5 12.5l4.5 4.5L19 7.5\"/></svg></div>";

const char MARK_BAD[] PROGMEM =
  "<div class=\"mark bad\"><svg width=\"30\" height=\"30\" viewBox=\"0 0 24 24\" fill=\"none\" stroke=\"#fff\" "
  "stroke-width=\"3\" stroke-linecap=\"round\" stroke-linejoin=\"round\"><path d=\"M6 6l12 12M18 6L6 18\"/></svg></div>";

const char BODY_INDEX[] PROGMEM = R"rawliteral(
<h1>Sign in to class</h1>
<p class="sub">Type your name or student number. Each phone can sign in once.</p>
<form action="/submit">
  <label for="n">Name or student number</label>
  <input id="n" type="text" name="name" autocomplete="name" maxlength="30" required>
  <button class="btn" type="submit">Mark me present</button>
</form>
<details>
  <summary>Instructor</summary>
  <form method="POST" action="/admin">
    <label for="p">Password</label>
    <input id="p" type="password" name="pass" required>
    <button class="btn alt" type="submit">Open roster</button>
  </form>
</details>
)rawliteral";

const char BODY_LOGGED[] PROGMEM = R"rawliteral(
<h1>You&rsquo;re marked present</h1>
<p class="sub">You can close this page and disconnect from the Wi-Fi.</p>
)rawliteral";

const char BODY_DUPLICATE[] PROGMEM = R"rawliteral(
<h1>Already signed in</h1>
<p class="sub">This phone has already been used to sign in. Only one sign-in per device is allowed.</p>
)rawliteral";

const char BODY_BAD_PASS[] PROGMEM = R"rawliteral(
<h1>Wrong password</h1>
<p class="sub">Check the password and try again.</p>
<a class="btn alt" href="/">Back to sign-in</a>
)rawliteral";

const char BODY_LOCKED[] PROGMEM = R"rawliteral(
<h1>Too many attempts</h1>
<p class="sub">Wait 30 seconds, then try the password again.</p>
<a class="btn alt" href="/">Back to sign-in</a>
)rawliteral";

const char BODY_SESSION_OVER[] PROGMEM = R"rawliteral(
<h1>Session ended</h1>
<p class="sub">Log in again from the Instructor section to open the roster.</p>
<a class="btn alt" href="/">Back to sign-in</a>
)rawliteral";

const char BODY_CLEARED[] PROGMEM = R"rawliteral(
<h1>Roster cleared</h1>
<p class="sub">The file was deleted and the box is reset.</p>
)rawliteral";

void sendPage(const String &body) {
  String html;
  html.reserve(2800 + body.length());
  html += PAGE_HEAD;
  html += body;
  html += PAGE_FOOT;
  server.send(200, "text/html", html);
}

// ========================================================
// ADMIN SESSION HELPERS
// ========================================================
void startAdminSession() {
  char tok[17];
  snprintf(tok, sizeof(tok), "%08x%08x", (unsigned int)esp_random(), (unsigned int)esp_random());
  adminToken = String(tok);
  adminExpiry = millis() + ADMIN_SESSION_MS;
}

bool adminAuthed() {
  if (server.method() != HTTP_POST) return false;
  if (adminToken.length() == 0 || !server.hasArg("t")) return false;
  if ((long)(millis() - adminExpiry) > 0) {
    adminToken = "";
    return false;
  }
  if (server.arg("t") != adminToken) return false;
  adminExpiry = millis() + ADMIN_SESSION_MS;
  return true;
}

String adminButton(const char* action, const char* label, const char* cls, const char* formExtra) {
  String f = "<form method=\"POST\" action=\"";
  f += action;
  f += "\"";
  f += formExtra;
  f += "><input type=\"hidden\" name=\"t\" value=\"";
  f += adminToken;
  f += "\"><button class=\"btn ";
  f += cls;
  f += "\" type=\"submit\">";
  f += label;
  f += "</button></form>";
  return f;
}

void sendDashboard() {
  String body = "<h1>Roster</h1><div class=\"count\">";
  body += String(totalAttendees);
  body += "</div><p class=\"sub\">signed in for this session</p>";
  
  // Primary CSV download route
  body += adminButton("/download", "Download full roster (.csv)", "", "");

  // Fallbacks if phone CNA blocks file downloads
  body += "<div class=\"panel\">";
  body += "<h3 style=\"margin:0 0 8px;\">Can't Download on Phone?</h3>";
  body += "<p class=\"sub\" style=\"margin-bottom:12px;\">Mobile captive popups block file saving. Launch your phone's browser or copy the text directly:</p>";
  
  // 1. Launch real Android Chrome via Intent
  body += "<a class=\"btn blue\" style=\"margin-top:0;\" href=\"intent://192.168.4.1/browserdownload#Intent;scheme=http;package=com.android.chrome;end\">Open in Chrome & Download</a>";
  
  // 2. In-browser Copyable Text Area
  body += adminButton("/view", "View / Copy CSV Text", "alt", "");
  body += "</div>";

  // Panel to continue into the next class
  body += "<div class=\"panel\">";
  body += "<h3 style=\"margin:0 0 8px;\">Start Next Class</h3>";
  body += "<p class=\"sub\" style=\"margin-bottom:14px;\">Keeps previous records in the .csv and resets attendee counter for the next group.</p>";
  body += "<form method=\"POST\" action=\"/nextclass\">";
  body += "<input type=\"hidden\" name=\"t\" value=\"" + adminToken + "\">";
  body += "<label for=\"prev\">Finished Class Name</label>";
  body += "<input id=\"prev\" type=\"text\" name=\"prev\" placeholder=\"e.g. Math 101\" required style=\"margin-bottom:10px;\">";
  body += "<label for=\"nxt\">Next Class Name</label>";
  body += "<input id=\"nxt\" type=\"text\" name=\"nxt\" placeholder=\"e.g. Physics 201\" required>";
  body += "<button class=\"btn blue\" type=\"submit\">Save & Continue to Next Class</button>";
  body += "</form></div>";

  body += adminButton("/clear", "Clear all data (Wipe CSV)", "warn",
                      " onsubmit=\"return confirm('Delete all saved classes from memory? This cannot be undone.')\"");
  body += "<a class=\"btn alt\" href=\"/\">Back to sign-in</a>";
  sendPage(body);
}

// ========================================================
// SENSOR & BATTERY SAMPLING
// ========================================================
float readDistanceOnce() {
  digitalWrite(TRIG_PIN, LOW);
  delayMicroseconds(2);
  digitalWrite(TRIG_PIN, HIGH);
  delayMicroseconds(10);
  digitalWrite(TRIG_PIN, LOW);

  unsigned long duration = pulseIn(ECHO_PIN, HIGH, 30000UL);
  if (duration == 0) return -1.0f;

  float cm = duration * 0.0343f / 2.0f;
  if (cm > MAX_DISTANCE_CM) return -1.0f;
  return cm;
}

float readDistance() {
  float sum = 0.0f;
  int valid = 0;
  for (int i = 0; i < SAMPLES; i++) {
    float d = readDistanceOnce();
    if (d > 0.0f) {
      sum += d;
      valid++;
    }
    delay(10);
  }
  return valid ? (sum / valid) : -1.0f;
}

void readBattery() {
  long mvSum = 0;
  const int ADC_SAMPLES = 20;

  for (int i = 0; i < ADC_SAMPLES; i++) {
    mvSum += analogReadMilliVolts(BATTERY_PIN);
    delay(2);
  }

  float pinVoltage = (mvSum / (float)ADC_SAMPLES) / 1000.0f;
  batteryVoltage = pinVoltage * DIVIDER_RATIO;

  int pct = (int)(((batteryVoltage - BATTERY_MIN_V) / (BATTERY_MAX_V - BATTERY_MIN_V)) * 100.0f);
  batteryPercent = constrain(pct, 0, 100);
}

void drawBatteryIcon(int x, int y, int percent) {
  display.drawRect(x, y, 18, 8, SSD1306_WHITE);
  display.fillRect(x + 18, y + 2, 2, 4, SSD1306_WHITE);

  int fillWidth = map(percent, 0, 100, 0, 14);
  fillWidth = constrain(fillWidth, 0, 14);

  if (fillWidth > 0) {
    display.fillRect(x + 2, y + 2, fillWidth, 4, SSD1306_WHITE);
  }
}

void showStartupScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  display.drawRect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, SSD1306_WHITE);

  display.setTextSize(1);
  display.setCursor(18, 12);
  display.print("ATTENDANCE BOX");
  display.drawLine(10, 24, 118, 24, SSD1306_WHITE);

  display.setCursor(22, 32);
  display.print("Initializing...");

  display.drawRect(24, 46, 80, 8, SSD1306_WHITE);
  display.display();

  for (int w = 0; w <= 76; w += 4) {
    display.fillRect(26, 48, w, 4, SSD1306_WHITE);
    display.display();
    delay(35);
  }

  delay(400);
}

// ========================================================
// IDLE FACE ANIMATOR
// ========================================================
void drawAnimatedFace(int cx, int cy) {
  unsigned long now = millis();
  if (now - stateChangeTimer > nextActionDelay) {
    stateChangeTimer = now;
    int roll = random(0, 10);

    if (roll < 5) {
      currentFaceState = FACE_IDLE;
      eyeShiftX = 0;
      nextActionDelay = random(2000, 4000); 
    } else if (roll < 8) {
      currentFaceState = FACE_BLINK;
      nextActionDelay = 180;
    } else {
      currentFaceState = FACE_LOOK_SIDE;
      eyeShiftX = (random(0, 2) == 0) ? -4 : 4;
      nextActionDelay = random(1200, 2200);
    }
  }

  int leftEyeX  = cx - 18;
  int rightEyeX = cx + 18;
  int eyeY      = cy - 4;

  if (currentFaceState == FACE_BLINK) {
    display.drawLine(leftEyeX - 6,  eyeY,     leftEyeX + 6,  eyeY,     SSD1306_WHITE);
    display.drawLine(leftEyeX - 6,  eyeY + 1, leftEyeX + 6,  eyeY + 1, SSD1306_WHITE);
    display.drawLine(rightEyeX - 6, eyeY,     rightEyeX + 6, eyeY,     SSD1306_WHITE);
    display.drawLine(rightEyeX - 6, eyeY + 1, rightEyeX + 6, eyeY + 1, SSD1306_WHITE);
  } else {
    display.fillRoundRect(leftEyeX - 7,  eyeY - 9, 14, 18, 5, SSD1306_WHITE);
    display.fillRoundRect(rightEyeX - 7, eyeY - 9, 14, 18, 5, SSD1306_WHITE);

    display.fillCircle(leftEyeX + eyeShiftX,  eyeY, 3, SSD1306_BLACK);
    display.fillCircle(rightEyeX + eyeShiftX, eyeY, 3, SSD1306_BLACK);
  }

  display.drawPixel(cx - 3, cy + 12, SSD1306_WHITE);
  display.drawLine(cx - 2, cy + 13, cx + 2, cy + 13, SSD1306_WHITE);
  display.drawPixel(cx + 3, cy + 12, SSD1306_WHITE);
}

// ========================================================
// OLED DISPLAY ROUTINES
// ========================================================
void updateDisplay() {
  static unsigned long lastBatteryRead = 0;
  if (lastBatteryRead == 0 || millis() - lastBatteryRead > 5000) {
    lastBatteryRead = millis();
    readBattery();
  }

  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("AP Active");

  display.setCursor(62, 0);
  display.print(batteryVoltage, 1);
  display.print("V");

  drawBatteryIcon(106, 0, batteryPercent);
  display.drawLine(0, 10, 128, 10, SSD1306_WHITE);

  drawAnimatedFace(46, 34);

  display.drawLine(86, 16, 86, 58, SSD1306_WHITE);

  display.setTextSize(1);
  display.setCursor(92, 18);
  display.print("PRES");

  display.setTextSize(2);
  display.setCursor(92, 30);
  if (totalAttendees < 10) display.print(" ");
  display.print(totalAttendees);

  display.setTextSize(1);
  display.setCursor(0, 56);
  display.print("Last:");
  String attendeeStr = String(lastAttendeeRTC);
  if (attendeeStr.length() > 14) {
    display.print(attendeeStr.substring(0, 12) + "..");
  } else {
    display.print(attendeeStr);
  }

  display.display();
}

void showPersistentSleepScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  display.drawBitmap(22, 16, sleep_face_bmp, 24, 24, SSD1306_WHITE);

  display.setTextSize(1);
  display.setCursor(54, 30);
  display.print("z");

  display.setTextSize(2);
  display.setCursor(66, 20);
  display.print("Z");

  display.setTextSize(3);
  display.setCursor(84, 8);
  display.print("Z");

  display.setTextSize(1);
  display.setCursor(16, 50);
  display.print("Sleeping (Walk Up)");

  display.display();
}

// ========================================================
// LIGHT SLEEP PROXIMITY LOOP
// ========================================================
void enterPowerSavingSleep() {
  Serial.println("Entering light sleep with persistent display...");

  showPersistentSleepScreen();
  delay(50);

  dnsServer.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_OFF);

  while (true) {
    esp_sleep_enable_timer_wakeup(SLEEP_POLL_INTERVAL_S * 1000000ULL);
    esp_light_sleep_start();

    // 2. Take a single ping instead of 5 looped samples:
    float currentDist = readDistanceOnce();

    if (currentDist > 0.0f && currentDist <= (float)DETECTION_DISTANCE_CM) {
      Serial.println("Target detected! Waking up attendance system...");
      break;
    }
  }

  WiFi.mode(WIFI_AP);
  WiFi.softAP(ssid);
  dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());
  updateDisplay();
  lastActivityTime = millis();
  lastDisplayRefresh = millis();
}

// ========================================================
// SETUP
// ========================================================
void setup() {
  Serial.begin(115200);

  pinMode(TRIG_PIN, OUTPUT);
  pinMode(ECHO_PIN, INPUT);
  digitalWrite(TRIG_PIN, LOW);

  pinMode(BATTERY_PIN, INPUT);
  analogSetPinAttenuation(BATTERY_PIN, ADC_11db);

  if (!display.begin(SSD1306_SWITCHCAPVCC)) {
    Serial.println("SSD1306 SPI init failed!");
  }

  showStartupScreen();

  if (!LittleFS.begin(true)) {
    Serial.println("Error mounting LittleFS");
    return;
  }

  // Restore attendee count for current active block on boot
  if (totalAttendees == 0 && LittleFS.exists("/attendance.csv")) {
    File file = LittleFS.open("/attendance.csv", "r");
    while (file.available()) {
      String line = file.readStringUntil('\n');
      line.trim();
      if (line.startsWith("=== CLASS:")) {
        totalAttendees = 0; // Reset count per section
      } else if (line.length() > 0 && !line.startsWith("===")) {
        totalAttendees++;
      }
    }
    file.close();
  }

  WiFi.mode(WIFI_AP);
  WiFi.softAP(ssid);
  dnsServer.start(DNS_PORT, "*", WiFi.softAPIP());

  server.on("/", []() {
    lastActivityTime = millis();
    sendPage(BODY_INDEX);
  });

  server.on("/submit", []() {
    lastActivityTime = millis();
    if (server.hasArg("name")) {
      String clientIP = server.client().remoteIP().toString();

      if (submittedIPs.indexOf(clientIP) >= 0) {
        sendPage(String(MARK_BAD) + BODY_DUPLICATE);
        return;
      }

      String studentName = server.arg("name");
      studentName.replace("\r", " ");
      studentName.replace("\n", " ");
      studentName.trim();
      if (studentName.length() == 0) {
        sendPage(BODY_INDEX);
        return;
      }

      File file = LittleFS.open("/attendance.csv", FILE_APPEND);
      if (file) {
        file.print(studentName + "\n");
        file.close();
      }

      submittedIPs += clientIP + ",";
      totalAttendees++;
      studentName.toCharArray(lastAttendeeRTC, sizeof(lastAttendeeRTC));
      updateDisplay();

      sendPage(String(MARK_OK) + BODY_LOGGED);
    }
  });

  server.on("/admin", []() {
    lastActivityTime = millis();

    if (server.method() != HTTP_POST || !server.hasArg("pass")) {
      sendPage(BODY_INDEX);
      return;
    }

    if ((long)(millis() - loginLockUntil) < 0) {
      sendPage(String(MARK_BAD) + BODY_LOCKED);
      return;
    }

    if (server.arg("pass") == ADMIN_PASS) {
      loginFails = 0;
      startAdminSession();
      sendDashboard();
    } else {
      loginFails++;
      if (loginFails >= MAX_LOGIN_FAILS) {
        loginFails = 0;
        loginLockUntil = millis() + LOGIN_LOCK_MS;
      }
      sendPage(String(MARK_BAD) + BODY_BAD_PASS);
    }
  });

  server.on("/roster", []() {
    lastActivityTime = millis();
    if (!adminAuthed()) {
      sendPage(String(MARK_BAD) + BODY_SESSION_OVER);
      return;
    }
    sendDashboard();
  });

  // Standard direct download (POST authenticated)
  server.on("/download", []() {
    lastActivityTime = millis();
    if (!adminAuthed()) {
      sendPage(String(MARK_BAD) + BODY_SESSION_OVER);
      return;
    }
    if (LittleFS.exists("/attendance.csv")) {
      File file = LittleFS.open("/attendance.csv", "r");
      server.sendHeader("Content-Disposition", "attachment; filename=\"attendance.csv\"");
      server.sendHeader("Connection", "close");
      server.streamFile(file, "text/csv");
      file.close();
    } else {
      server.send(404, "text/plain", "No attendance data found.");
    }
  });

  // Direct download route for the external browser (GET endpoint)
  server.on("/browserdownload", []() {
    lastActivityTime = millis();
    if (LittleFS.exists("/attendance.csv")) {
      File file = LittleFS.open("/attendance.csv", "r");
      server.sendHeader("Content-Disposition", "attachment; filename=\"attendance.csv\"");
      server.sendHeader("Connection", "close");
      server.streamFile(file, "text/csv");
      file.close();
    } else {
      server.send(404, "text/plain", "No attendance data found.");
    }
  });

  // View / Copy text route (Zero file download dependency)
  server.on("/view", HTTP_POST, []() {
    lastActivityTime = millis();
    if (!adminAuthed()) {
      sendPage(String(MARK_BAD) + BODY_SESSION_OVER);
      return;
    }

    String csvContent = "";
    if (LittleFS.exists("/attendance.csv")) {
      File file = LittleFS.open("/attendance.csv", "r");
      while (file.available()) {
        csvContent += (char)file.read();
      }
      file.close();
    } else {
      csvContent = "No records logged yet.";
    }

    String body = "<h1>Roster Data</h1>";
    body += "<p class=\"sub\">Copy directly into Sheets, Excel, or Notes:</p>";
    body += "<textarea id=\"csvBox\" rows=\"10\" readonly style=\"font-family:monospace;white-space:pre;\">" + csvContent + "</textarea>";
    body += "<button class=\"btn\" onclick=\"copyText()\">Copy to Clipboard</button>";
    body += "<script>";
    body += "function copyText(){";
    body += "var copyBox = document.getElementById('csvBox');";
    body += "copyBox.select();";
    body += "copyBox.setSelectionRange(0, 99999);";
    body += "navigator.clipboard.writeText(copyBox.value);";
    body += "alert('Copied to clipboard!');";
    body += "}";
    body += "</script>";
    body += adminButton("/roster", "Back to Dashboard", "alt", "");
    sendPage(body);
  });

  // Route: Continue to Next Class (Without wiping CSV)
  server.on("/nextclass", HTTP_POST, []() {
    lastActivityTime = millis();
    if (!adminAuthed()) {
      sendPage(String(MARK_BAD) + BODY_SESSION_OVER);
      return;
    }

    String prevName = server.arg("prev");
    String nxtName  = server.arg("nxt");

    prevName.replace("\r", " "); prevName.replace("\n", " "); prevName.trim();
    nxtName.replace("\r", " ");  nxtName.replace("\n", " ");  nxtName.trim();

    if (prevName.length() == 0) prevName = "Previous Class";
    if (nxtName.length() == 0)  nxtName  = "Next Class";

    File file = LittleFS.open("/attendance.csv", FILE_APPEND);
    if (file) {
      file.print("\n=== END OF CLASS: " + prevName + " ===\n\n");
      file.print("=== CLASS: " + nxtName + " ===\n");
      file.close();
    }

    submittedIPs = "";
    totalAttendees = 0;
    strcpy(lastAttendeeRTC, "None");
    updateDisplay();

    String body = String(MARK_OK) + "<h1>Switched to: " + nxtName + "</h1>";
    body += "<p class=\"sub\">Records for <strong>" + prevName + "</strong> are preserved. The box is ready for the next class.</p>";
    body += adminButton("/roster", "Back to Admin Dashboard", "alt", "");
    sendPage(body);
  });

  // Route: Hard Wipe
  server.on("/clear", []() {
    lastActivityTime = millis();
    if (!adminAuthed()) {
      sendPage(String(MARK_BAD) + BODY_SESSION_OVER);
      return;
    }
    LittleFS.remove("/attendance.csv");
    submittedIPs = "";
    totalAttendees = 0;
    strcpy(lastAttendeeRTC, "None");
    updateDisplay();

    String body = String(MARK_OK) + BODY_CLEARED;
    body += adminButton("/roster", "Back to roster", "alt", "");
    sendPage(body);
  });

  server.onNotFound([]() {
    lastActivityTime = millis();
    sendPage(BODY_INDEX);
  });

  server.begin();
  updateDisplay();
  lastActivityTime = millis();
  lastDisplayRefresh = millis();
}

// ========================================================
// MAIN LOOP
// ========================================================
void loop() {
  dnsServer.processNextRequest();
  server.handleClient();

  if (millis() - lastDisplayRefresh >= DISPLAY_INTERVAL) {
    lastDisplayRefresh = millis();
    updateDisplay();
  }

  if (millis() - lastActivityTime > IDLE_TIMEOUT_MS) {
    enterPowerSavingSleep();
  }
}