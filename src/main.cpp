#include <Arduino.h>
#include <LittleFS.h>
#include "student_db/student_db.h"
#include "class_db/class_db.h"
#include "admin_logger/admin_logger.h"
#include "wifi_manager/wifi_manager.h"

// Core system modules
StudentDB   studentDB(true);
ClassDB     classDB(true);
AdminLogger adminLogger(studentDB, classDB, true);
WifiUtility wifiUtil(80, true);

void setup() {
    Serial.begin(115200);
    delay(1000);

    // 0. Hardware Check (16 MB Flash + 8 MB PSRAM + LittleFS)
    Serial.println("\n--- System Hardware Check ---");
    Serial.printf("[SYS] Flash Size: %u MB\n", ESP.getFlashChipSize() / (1024 * 1024));
    Serial.printf("[SYS] PSRAM Found: %s | Total: %u KB | Free: %u KB\n",
                  psramFound() ? "YES" : "NO",
                  ESP.getPsramSize() / 1024,
                  ESP.getFreePsram() / 1024);

    if (LittleFS.begin(true)) {
        Serial.printf("[SYS] LittleFS Total: %u KB | Used: %u KB\n",
                      LittleFS.totalBytes() / 1024,
                      LittleFS.usedBytes() / 1024);
    } else {
        Serial.println("[SYS] LittleFS mount failed!");
    }
    Serial.println("-----------------------------\n");

    // 1. Initialize StudentDB (PSRAM), ClassDB (SRAM), and restore active class
    if (!adminLogger.begin()) {
        Serial.println("[MAIN] AdminLogger initialization failed!");
    }

    // 2. Configure Admin credentials + trusted MAC
    adminLogger.setAdminAccount("admin", "pass1234", "2A:AE:88:F5:96:9B");

    // 3. Bind AdminLogger to WifiUtility
    wifiUtil.bindAdminLogger(&adminLogger);

    // 4. Smart root: Start -> /index.html | Enroll -> /enroll.html | Admin -> /admin.html
    wifiUtil.addSmartRootRoute("/index.html", "/enroll.html", "/admin.html");

    // 5. Protected direct route to /admin + REST API endpoints
    wifiUtil.addProtectedRoute("/admin", "/admin.html");
    wifiUtil.addRoute("/verify", "/verify.html");
    wifiUtil.registerApiRoutes();

    // 6. Start Open Soft-AP, Captive Portal, and Web Server
    wifiUtil.begin("College_Attendance_AP");
}

void loop() {
    wifiUtil.loop(); // Process DNS and auto-disconnect timers
}