#include <ESP8266WiFi.h>
#include <ESP8266WebServer.h>
#include <LittleFS.h>
#include <SPI.h>
#include <MFRC522.h>
#include <ArduinoJson.h>
#include <Esp.h>
#include <time.h>
#include <map>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecureBearSSL.h>

/*****************************************************************************************************/
/*****************************************************************************************************/
/*****************************************************************************************************/

//                                    USER Modification Variables
//
//

#define TESTING_MODE 1

#define BUFFER_SECONDS 15

// ===================== Wi-Fi Setup =====================
const char *ssid = "IOT-VPMS";       // replace with your Wi-Fi SSID
const char *password = "CSVPMS2025"; // replace with Wi-Fi password

const char *ADMIN_PASSWORD = "admin1234"; // Admin page password

//
//
//
/*****************************************************************************************************/
/*****************************************************************************************************/
/*****************************************************************************************************/

// Track vehicles currently parked: UID -> entry timestamp (millis)
std::map<String, unsigned long> parkedVehicles;

int chargePerHour = 1; // for testing we are charging ₹1/hr ; 1min = 1hr

unsigned long hoursCharged;
unsigned long leftover;

//======================================================================== EMAIL Notification ===================================
// Replace with your deployed Google Apps Script Web App URL
// String scriptUrl = "";

String scriptUrl = "https://script.google.com/macros/s/AKfycbwv8me7tZGmGsvLa6RIVDmasOuY5HtdibxiVMLkxeHD8tuYZCKIyPrY_gwJEXK7TtV4/exec";

// ===================== RFID Pins =====================

#define SS_PIN_ENTRY D8
#define RST_PIN_ENTRY D2

#define SS_PIN_EXIT D1
#define RST_PIN_EXIT D0

MFRC522 mfrcEntry(SS_PIN_ENTRY, RST_PIN_ENTRY);
MFRC522 mfrcExit(SS_PIN_EXIT, RST_PIN_EXIT);

// ======================================================= auto fill UID ================

String lastScannedUID = "";

// ===================== Web Server =====================
ESP8266WebServer server(80);

// ===================== Database =====================
DynamicJsonDocument db(8192);

// ===================== Setup =====================
void setup()
{
  Serial.begin(115200); // Nano communication
  delay(1000);
  Serial.println("\nBooting NodeMCU...");
  Serial.print("Reset reason: ");
  Serial.println(ESP.getResetReason());

  // WiFi STA
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  Serial.print("[WIFI] Connecting");
  while (WiFi.status() != WL_CONNECTED)
  {
    delay(500);
    Serial.print(".");
  }
  Serial.print("\n[WIFI] Connected. IP: ");
  Serial.println(WiFi.localIP());

  // Configure NTP
  configTime(5 * 3600, 30 * 60, "pool.ntp.org", "time.nist.gov"); // adjust GMT offset +5:30
  Serial.println("Waiting for time sync...");
  time_t now = time(nullptr);
  while (now < 100000)
  { // wait until NTP time is received
    delay(500);
    Serial.print(".");
    now = time(nullptr);
  }
  Serial.println("\nTime synced: " + String(ctime(&now)));

  // Start LittleFS
  if (!LittleFS.begin())
  {
    Serial.println("LittleFS mount failed!");
    return;
  }

  // Load DB
  if (LittleFS.exists("/db.json"))
  {
    File f = LittleFS.open("/db.json", "r");
    if (deserializeJson(db, f))
    {
      Serial.println("DB load failed, creating new");
      db.clear();
    }
    f.close();
  }
  if (!db.containsKey("slots"))
  {
    JsonArray arr = db.createNestedArray("slots");
    for (int i = 0; i < 5; i++)
      arr.add(0);
    saveDB();
  }
  if (!db.containsKey("users"))
  {
    db.createNestedArray("users");
    saveDB();
  }

  // Init SPI + RFID
  SPI.begin();
  mfrcEntry.PCD_Init();
  mfrcExit.PCD_Init();
  Serial.println("RFID readers ready");

  // Setup HTTP routes
  setupServer();

  server.begin();
  Serial.println("Web server started");
}

// ===================== Loop =====================
void loop()
{
  server.handleClient();
  checkRFIDReaders();

  if (Serial.available())
  {
    String line = Serial.readStringUntil('\n');
    line.trim();
    if (line.length() > 0)
    {
      handleNanoMessage(line);
    }
  }

  yield(); // let Wi-Fi and watchdog breathe
}

// ===================== Server Routes =====================
void setupServer()
{
  // index.html
  server.on("/", HTTP_GET, []()
            {
    if (!LittleFS.exists("/index.html")) {
      server.send(200, "text/plain", "index.html missing!");
      return;
    }
    File f = LittleFS.open("/index.html", "r");
    server.streamFile(f, "text/html");
    f.close(); });

  server.on("/admin.html", HTTP_GET, []()
            {
    if (!LittleFS.exists("/admin.html")) {
      server.send(404, "text/plain", "admin.html missing!");
      return;
    }
    File f = LittleFS.open("/admin.html", "r");
    server.streamFile(f, "text/html");
    f.close(); });

  server.on("/users.html", HTTP_GET, []()
            {
    if (!LittleFS.exists("/users.html")) {
      server.send(404, "text/plain", "users.html missing!");
      return;
    }
    File f = LittleFS.open("/users.html", "r");
    server.streamFile(f, "text/html");
    f.close(); });

  server.on("/user.html", HTTP_GET, []()
            {
    if (!LittleFS.exists("/user.html")) {
      server.send(404, "text/plain", "user.html missing!");
      return;
    }
    File f = LittleFS.open("/user.html", "r");
    server.streamFile(f, "text/html");
    f.close(); });

  server.on("/login.html", HTTP_GET, []()
            {
    if (!LittleFS.exists("/login.html")) {
      server.send(404, "text/plain", "login.html missing!");
      return;
    }
    File f = LittleFS.open("/login.html", "r");
    server.streamFile(f, "text/html");
    f.close(); });

  server.on("/about.html", HTTP_GET, []()
            {
    if (!LittleFS.exists("/about.html")) {
      server.send(404, "text/plain", "about.html missing!");
      return;
    }
    File f = LittleFS.open("/about.html", "r");
    server.streamFile(f, "text/html");
    f.close(); });

  // API: slots

  server.on("/api/admin_login", HTTP_POST, []()
            {
    if (!server.hasArg("plain")) {
      server.send(400, "text/plain", "No data");
      return;
    }

    DynamicJsonDocument req(256);
    if (deserializeJson(req, server.arg("plain"))) {
      server.send(400, "text/plain", "Invalid JSON");
      return;
    }

    const char *pass = req["password"];
    if (strcmp(pass, ADMIN_PASSWORD) == 0) {
      server.send(200, "application/json", "{\"status\":\"success\"}");
    } else {
      server.send(401, "application/json", "{\"status\":\"fail\"}");
    } });

  server.on("/api/status", HTTP_GET, []()
            {
    // safeguard: ensure slots always exists
    if (!db.containsKey("slots") || !db["slots"].is<JsonArray>()) {
      JsonArray arr = db.createNestedArray("slots");
      for (int i = 0; i < 5; i++) arr.add(0);
      saveDB();
    }

    String out;
    serializeJson(db["slots"], out);
    server.send(200, "application/json", out); });

  // ========== NEW API endpoints ==========

  // Register new user
  server.on("/api/register", HTTP_POST, []()
            {
    if (!server.hasArg("plain")) {
      server.send(400, "text/plain", "No data");
      return;
    }

    DynamicJsonDocument newUser(512);
    DeserializationError err = deserializeJson(newUser, server.arg("plain"));
    if (err) {
      server.send(400, "text/plain", "Invalid JSON");
      return;
    }

    const char *vehicle = newUser["vehicle"];
    const char *rfid = newUser["rfid"];

    JsonArray users = db["users"];
    for (JsonObject u : users) {
      if (strcmp(u["vehicle"], vehicle) == 0) {
        server.send(409, "text/plain", "Vehicle number already registered");
        return;
      }
      if (strcmp(u["rfid"], rfid) == 0) {
        server.send(409, "text/plain", "RFID UID already assigned");
        return;
      }
      yield();  // keep Wi-Fi alive
    }

    // No duplicates, safe to add
    newUser["balance"] = 0;
    users.add(newUser);
    saveDB();
    server.send(200, "text/plain", "User registered successfully"); });

  // Get user info
  server.on("/api/user/", HTTP_GET, []()
            { server.send(400, "text/plain", "Vehicle number missing"); });
  server.on("/api/user", HTTP_GET, []()
            { server.send(400, "text/plain", "Vehicle number missing"); });
  server.onNotFound([]()
                    {
    String uri = server.uri();
    if (uri.startsWith("/api/user/")) {
      String veh = uri.substring(strlen("/api/user/"));
      JsonArray users = db["users"];
      for (JsonObject u : users) {
        if (u["vehicle"] == veh) {
          String out;
          serializeJson(u, out);
          server.send(200, "application/json", out);
          return;
        }
      }
      server.send(404, "text/plain", "User not found");
    } else {
      server.send(404, "text/plain", "Not found");
    } });

  // Top-up wallet
  server.on("/api/topup", HTTP_POST, []()
            {
    if (server.hasArg("plain")) {
      DynamicJsonDocument req(256);
      if (deserializeJson(req, server.arg("plain"))) {
        server.send(400, "text/plain", "Invalid JSON");
        return;
      }
      String veh = req["vehicle"];
      int amt = req["amount"];
      JsonArray users = db["users"];
      for (JsonObject u : users) {
        if (u["vehicle"] == veh) {
          u["balance"] = (int)u["balance"] + amt;
          saveDB();
          String out;
          serializeJson(u, out);
          server.send(200, "application/json", out);
          return;
        }
      }
      server.send(404, "text/plain", "User not found");
    } });

  // =================================================== registered users page ========================

  // Get all registered users
  server.on("/api/users", HTTP_GET, []()
            {
    if (!db.containsKey("users") || !db["users"].is<JsonArray>()) {
      server.send(200, "application/json", "[]");  // return empty array if no users
      return;
    }

    String out;
    serializeJson(db["users"], out);
    server.send(200, "application/json", out); });

  //------------------------------------------------------ Edit and delete user

  // Update a user (e.g. edit UID or other fields)
  server.on("/api/update_user", HTTP_POST, []()
            {
    if (!server.hasArg("plain")) {
      server.send(400, "text/plain", "No data");
      return;
    }

    DynamicJsonDocument req(512);
    if (deserializeJson(req, server.arg("plain"))) {
      server.send(400, "text/plain", "Invalid JSON");
      return;
    }

    String veh = req["vehicle"];  // vehicle number is unique key
    JsonArray users = db["users"];
    for (JsonObject u : users) {
      if (u["vehicle"] == veh) {
        if (req.containsKey("name")) u["name"] = req["name"];
        if (req.containsKey("phone")) u["phone"] = req["phone"];
        if (req.containsKey("email")) u["email"] = req["email"];
        if (req.containsKey("rfid")) u["rfid"] = req["rfid"];
        if (req.containsKey("balance")) u["balance"] = req["balance"];
        saveDB();

        String out;
        serializeJson(u, out);
        server.send(200, "application/json", out);
        return;
      }
    }
    server.send(404, "text/plain", "User not found"); });

  // Delete a user
  server.on("/api/delete_user", HTTP_POST, []()
            {
    if (!server.hasArg("plain")) {
      server.send(400, "text/plain", "No data");
      return;
    }

    DynamicJsonDocument req(256);
    if (deserializeJson(req, server.arg("plain"))) {
      server.send(400, "text/plain", "Invalid JSON");
      return;
    }

    String veh = req["vehicle"];
    JsonArray users = db["users"];
    for (size_t i = 0; i < users.size(); i++) {
      JsonObject u = users[i];
      if (u["vehicle"] == veh) {
        users.remove(i);
        saveDB();
        server.send(200, "text/plain", "User deleted successfully");
        return;
      }
    }
    server.send(404, "text/plain", "User not found"); });

  // ================================================== Auto Scan UID for Admin page

  server.on("/api/scanUID", HTTP_GET, []()
            {
    if (lastScannedUID != "") {
      String json = "{\"uid\":\"" + lastScannedUID + "\"}";
      server.send(200, "application/json", json);
      lastScannedUID = "";  // clear after sending, so next scan is fresh
    } else {
      server.send(200, "application/json", "{\"uid\":\"\"}");
    } });
}

//======================================================================== EMAIL Notification ===================================

// ------------------------------------------------------ Email At Entry ----------------------------

// Format epoch time to human readable string
String formatTime(time_t t)
{
  struct tm *tmstruct = localtime(&t);
  char buf[30];
  strftime(buf, sizeof(buf), "%d-%m-%Y %H:%M:%S", tmstruct);
  return String(buf);
}

// Send parking entry email via Google Apps Script
void sendParkingEmail(String vehicle, String email, String endTime)
{
  if (WiFi.status() == WL_CONNECTED)
  {
    HTTPClient http;
    std::unique_ptr<BearSSL::WiFiClientSecure> client(new BearSSL::WiFiClientSecure);
    client->setInsecure(); // skip SSL certificate validation (ok for testing)

    http.begin(*client, scriptUrl); // use HTTPS client
    http.addHeader("Content-Type", "application/json");

    String payload = "{\"vehicle\":\"" + vehicle + "\",\"rate\":\"₹1/hr" + "\",\"endTime\":\"" + endTime + "\",\"email\":\"" + email + "\"}";

    int httpCode = http.POST(payload);
    String response = http.getString();
    Serial.printf("[EMAIL] HTTP %d: %s\n", httpCode, response.c_str());

    http.end();
  }
  else
  {
    Serial.println("[EMAIL] WiFi not connected!");
  }
}

// ------------------------------------------------------ Email After Exit ----------------------------

// Send parking exit email via Google Apps Script
void sendExitEmail(String vehicle, String email, String durationStr, int charge, int remainingBalance)
{
  if (WiFi.status() == WL_CONNECTED)
  {
    HTTPClient http;
    std::unique_ptr<BearSSL::WiFiClientSecure> client(new BearSSL::WiFiClientSecure);
    client->setInsecure();

    http.begin(*client, scriptUrl);
    http.addHeader("Content-Type", "application/json");

    String payload = "{\"vehicle\":\"" + vehicle + "\",\"hoursParked\":\"" + durationStr + "\",\"charge\":\"" + String(charge) + "\",\"remainingBalance\":\"" + String(remainingBalance) + "\",\"email\":\"" + email + "\"}";

    int httpCode = http.POST(payload);
    String response = http.getString();
    Serial.printf("[EXIT EMAIL] HTTP %d: %s\n", httpCode, response.c_str());

    http.end();
  }
  else
  {
    Serial.println("[EXIT EMAIL] WiFi not connected!");
  }
}

// ===================== RFID Handling =====================
void checkRFIDReaders()
{
  // -------------------------------------------------------------------------------------- Entry Gate --------
  if (mfrcEntry.PICC_IsNewCardPresent() && mfrcEntry.PICC_ReadCardSerial())
  {
    String uid = getUID(mfrcEntry);
    lastScannedUID = uid; // ✅ save latest scanned UID
    Serial.println("Entry RFID: " + uid);

    // Count occupied slots
    JsonArray slots = db["slots"];
    int occupiedCount = 0;
    for (JsonVariant s : slots)
    {
      if ((int)s != 0)
        occupiedCount++;
    }

    if (occupiedCount >= 5)
    {
      Serial.println("Access denied: Parking full!");
      mfrcEntry.PICC_HaltA();

      return;
    }

    JsonArray users = db["users"];
    JsonObject foundUser; // this will hold a reference

    for (JsonObject u : users)
    {
      if (u["rfid"] == uid)
      {
        foundUser = u;
        break;
      }
      yield(); // allow WiFi tasks
    }

    if (foundUser.isNull())
    {
      Serial.println("Access denied: User not registered");
    }
    else if ((int)foundUser["balance"] < 200)
    {
      Serial.println("Access denied: Insufficient balance");
    }
    else if (foundUser["inParking"] == true)
    {
      Serial.println("Access denied: Already inside");
    }
    else
    {
      Serial.println("Access granted, opening gate");
      sendNanoCommand("open_gate", "entry");

      // Store entry info
      time_t now = time(nullptr); // get current NTP epoch time
      foundUser["entryTime"] = now;
      foundUser["inParking"] = true;

      // Entry: mark first free slot as occupied
      for (size_t i = 0; i < slots.size(); i++)
      {
        if ((int)slots[i] == 0)
        {
          // slots[i] = 1;  // ✅ valid
          break;
        }
      }

      saveDB();

      //======================================================================== EMAIL Notification ===================================

      // === Send Email Notification ===
      String veh = foundUser["vehicle"].as<String>();
      String email = foundUser["email"].as<String>();
      time_t endEpoch = now + 60; // 1 hour from entry
      String endTime = formatTime(endEpoch);
      sendParkingEmail(veh, email, endTime);
    }

    mfrcEntry.PICC_HaltA();
  }

  // -------------------------------------------------------------------------------------------------------- Exit Gate --------

  if (mfrcExit.PICC_IsNewCardPresent() && mfrcExit.PICC_ReadCardSerial())
  {
    String uid = getUID(mfrcExit);
    Serial.println("Exit RFID: " + uid);

    JsonArray users = db["users"];
    JsonObject foundUser;

    for (JsonObject u : users)
    {
      if (u["rfid"] == uid)
      {
        foundUser = u;
        break;
      }
      yield();
    }

    if (foundUser.isNull())
    {
      Serial.println("Exit denied: User not found");
    }
    else if (!foundUser["inParking"])
    {
      Serial.println("Exit denied: User was not inside");
    }
    else
    {
      time_t entryTime = foundUser["entryTime"] | 0;
      time_t currentTime = time(nullptr);
      unsigned long durationSeconds = currentTime - entryTime;

      // For testing mode (1 min = 1 hr), use this:
      // float charge = (durationSeconds / 60.0) * 15;

      // For real time charging (actual seconds), use this:
      // float chargeFloat = (durationSeconds / 3600.0) * 15;
      // int charge = ceil(chargeFloat); // round up to nearest integer

      // Calculate hours, minutes, seconds
      unsigned long hours = durationSeconds / 3600;
      unsigned long minutes = (durationSeconds % 3600) / 60;
      unsigned long seconds = durationSeconds % 60;

      // Format duration string
      String durationStr = String(hours) + "h " + String(minutes) + "m " + String(seconds) + "s";

      // ==================== Charge Calculation ====================
      // unsigned long effectiveSeconds = durationSeconds;

#ifdef TESTING_MODE
      // In testing: treat 60s as 1h
      hoursCharged = durationSeconds / 60;
      leftover = durationSeconds % 60;
#else
      // Real mode
      hoursCharged = durationSeconds / 3600;
      leftover = durationSeconds % 3600;
#endif

      if (hoursCharged == 0)
      {
        hoursCharged = 1; // Minimum 1 hour
      }
      else if (leftover > BUFFER_SECONDS)
      {
        hoursCharged++; // Round up if more than 15 sec
      }

      // int charge = hoursCharged * 15;
      int charge = hoursCharged * chargePerHour;

      int balance = foundUser["balance"] | 0;

      if (balance < charge)
      {
        Serial.println("Exit denied: Insufficient balance to pay charges");
        return;
      }

      foundUser["balance"] = balance - charge;
      foundUser["inParking"] = false;
      foundUser.remove("entryTime");

      // Free the occupied slot
      JsonArray slots = db["slots"]; // ✅ declare slots here
      for (size_t i = 0; i < slots.size(); i++)
      {
        if ((int)slots[i] == 1)
        { // mark the first occupied slot as free
          // slots[i] = 0;            // valid assignment
          break;
        }
      }

      saveDB();

      Serial.printf("Exit granted. Deducted ₹%d. New balance: ₹%d\n", charge, (int)foundUser["balance"]);
      sendNanoCommand("open_gate", "exit");

      //======================================================================== EMAIL Notification - Exit ===================================

      foundUser["balance"] = balance - charge;
      foundUser["inParking"] = false;
      foundUser.remove("entryTime");

      // Send exit email
      String veh = foundUser["vehicle"].as<String>();
      String email = foundUser["email"].as<String>();
      sendExitEmail(veh, email, durationStr, charge, (int)foundUser["balance"]);
    }

    mfrcExit.PICC_HaltA();
  }
}

//-------------
String getUID(MFRC522 &reader)
{
  String uid = "";
  for (byte i = 0; i < reader.uid.size; i++)
  {
    if (reader.uid.uidByte[i] < 0x10)
      uid += "0";
    uid += String(reader.uid.uidByte[i], HEX);
    if (i < reader.uid.size - 1)
      uid += " ";
  }
  uid.toUpperCase();
  return uid;
}

// ===================== Serial to Nano =====================
void sendNanoCommand(const char *type, const char *which)
{
  StaticJsonDocument<128> j;
  j["type"] = type;
  j["which"] = which;
  String s;
  serializeJson(j, s);
  Serial.println(s);
}

void handleNanoMessage(String &line)
{
  StaticJsonDocument<256> msg;
  if (deserializeJson(msg, line))
    return;

  const char *type = msg["type"];
  if (strcmp(type, "status_update") == 0)
  {
    if (msg.containsKey("slot"))
    {
      JsonArray src = msg["slot"].as<JsonArray>();

      // recreate slots safely
      db.remove("slots"); // clear old
      JsonArray dst = db.createNestedArray("slots");

      for (size_t i = 0; i < src.size(); i++)
      {
        dst.add(src[i]);
        yield(); // prevents WDT during long JSON updates
      }

      // if Nano sends fewer than 5 slots, pad them
      while (dst.size() < 5)
      {
        dst.add(0);
      }

      saveDB();
    }
  }
}

// ===================== Helpers =====================
void saveDB()
{
  File f = LittleFS.open("/db.json", "w");
  if (!f)
  {
    Serial.println("DB save failed!");
    return;
  }
  serializeJson(db, f);
  f.flush(); // force flash write
  yield();   // FS writes can take >100ms
  f.close();
}