#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <DNSServer.h>
#include <LittleFS.h>
#include <ESPAsyncWebServer.h>
#include <esp_wifi.h>
#include <tcpip_adapter.h>
#include "../admin_logger/admin_logger.h"

#define MAX_AP_STATIONS 10

struct PendingKick {
    uint16_t aid;
    unsigned long kickAtMs;
    bool active;
};

class WifiUtility {
private:
    AsyncWebServer server;
    DNSServer dnsServer;
    AdminLogger* adminLogger;
    bool enable_debug;

    unsigned long disconnectDelayMs;
    PendingKick kickQueue[MAX_AP_STATIONS];
    portMUX_TYPE kickMux = portMUX_INITIALIZER_UNLOCKED;

    // Resolve incoming HTTP client IP to its MAC address (and optionally its AP station AID)
    bool getClientMac(IPAddress clientIP, char* outMac, size_t maxLen, uint16_t* outAid = nullptr) {
        wifi_sta_list_t wifi_sta_list;
        tcpip_adapter_sta_list_t adapter_sta_list;
        memset(&wifi_sta_list, 0, sizeof(wifi_sta_list));
        memset(&adapter_sta_list, 0, sizeof(adapter_sta_list));

        if (esp_wifi_ap_get_sta_list(&wifi_sta_list) != ESP_OK) return false;
        if (tcpip_adapter_get_sta_list(&wifi_sta_list, &adapter_sta_list) != ESP_OK) return false;

        uint32_t targetIP = static_cast<uint32_t>(clientIP);
        for (int i = 0; i < adapter_sta_list.num; i++) {
            if (adapter_sta_list.sta[i].ip.addr == targetIP) {
                const uint8_t* mac = adapter_sta_list.sta[i].mac;
                snprintf(outMac, maxLen, "%02X:%02X:%02X:%02X:%02X:%02X",
                         mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
                if (outAid) {
                    uint16_t aid = 0;
                    if (esp_wifi_ap_get_sta_aid(mac, &aid) == ESP_OK) {
                        *outAid = aid;
                    }
                }
                return true;
            }
        }
        return false;
    }

    // Check if incoming HTTP client IP belongs to the Admin
    bool isClientAdmin(IPAddress clientIP) {
        if (!adminLogger) return false;
        char macStr[18];
        if (!getClientMac(clientIP, macStr, sizeof(macStr))) return false;
        return adminLogger->isAdminMac(macStr);
    }

    // Fast auth check: trusted Admin MAC passes immediately; others need Basic Auth
    bool isAdminAuthorized(AsyncWebServerRequest* request) {
        if (!adminLogger) return false;
        if (isClientAdmin(request->client()->remoteIP())) return true;

        const AdminAccount& admin = adminLogger->getAdminAccount();
        if (request->authenticate(admin.username, admin.password)) return true;

        request->requestAuthentication();
        return false;
    }

    // Safely extract a required POST parameter into a fixed char buffer
    bool getParam(AsyncWebServerRequest* request, const char* key, char* out, size_t maxLen) {
        if (!request->hasParam(key, true)) return false;
        const String& val = request->getParam(key, true)->value();
        if (val.length() == 0) return false;
        strncpy(out, val.c_str(), maxLen - 1);
        out[maxLen - 1] = '\0';
        return true;
    }

    // Schedule a connected station for auto-disconnect
    void scheduleKick(uint16_t aid, unsigned long customDelayMs = 0) {
        unsigned long delayMs = (customDelayMs > 0) ? customDelayMs : disconnectDelayMs;
        if (delayMs == 0 || aid == 0) return;

        unsigned long targetTime = millis() + delayMs;
        portENTER_CRITICAL(&kickMux);
        for (size_t i = 0; i < MAX_AP_STATIONS; i++) {
            if (!kickQueue[i].active || kickQueue[i].aid == aid) {
                kickQueue[i].aid      = aid;
                kickQueue[i].kickAtMs = targetTime;
                kickQueue[i].active   = true;
                break;
            }
        }
        portEXIT_CRITICAL(&kickMux);
    }

    // Clear a station from the queue if it disconnected on its own
    void cancelKick(uint16_t aid) {
        portENTER_CRITICAL(&kickMux);
        for (size_t i = 0; i < MAX_AP_STATIONS; i++) {
            if (kickQueue[i].active && kickQueue[i].aid == aid) {
                kickQueue[i].active = false;
                break;
            }
        }
        portEXIT_CRITICAL(&kickMux);
    }

    // Event-driven MAC capture -> skips Admin, forwards students to AdminLogger
    void handleStationConnected(const uint8_t* mac, uint16_t aid) {
        if (!adminLogger) return;

        char macStr[18];
        snprintf(macStr, sizeof(macStr), "%02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

        // Never log or disconnect the Admin device
        if (adminLogger->isAdminMac(macStr)) {
            if (enable_debug) Serial.printf("[WIFI] Admin connected (%s). Staying connected.\n", macStr);
            return;
        }

        // Only capture MACs and auto-disconnect during SESSION_MODE
        if (adminLogger->getMode() != SESSION_MODE) {
            if (enable_debug) Serial.println("[WIFI] Device connected (Non-session mode; staying connected).");
            return;
        }

        adminLogger->storeCapturedMac(macStr);
        scheduleKick(aid);
    }

public:
    WifiUtility(uint16_t port = 80, bool debug = true, unsigned long autoDisconnectMs = 4000)
        : server(port), adminLogger(nullptr), enable_debug(debug),
          disconnectDelayMs(autoDisconnectMs) {
        memset(kickQueue, 0, sizeof(kickQueue));
    }

    // 1. Bind AdminLogger as the controller for captured MACs and Admin checks
    void bindAdminLogger(AdminLogger* logger) {
        adminLogger = logger;
    }

    // Optional: Adjust auto-disconnect delay at runtime (0 = disabled)
    void setAutoDisconnectDelay(unsigned long ms) {
        disconnectDelayMs = ms;
    }

    // 2. Standard router: Link a URL path to an HTML file stored in LittleFS
    void addRoute(const char* uri, const char* htmlFilePath) {
        String path = htmlFilePath;
        server.on(uri, HTTP_GET, [path](AsyncWebServerRequest* request) {
            if (LittleFS.exists(path)) {
                request->send(LittleFS, path, "text/html");
            } else {
                request->send(404, "text/plain", "Page not found: " + path);
            }
        });

        if (enable_debug) {
            Serial.printf("[WIFI] Route linked: %s -> %s\n", uri, htmlFilePath);
        }
    }

    // 3. Smart root ("/"):
    //    - Admin MAC               -> adminHtmlPath
    //    - Student + EDIT_MODE     -> enrollHtmlPath
    //    - Student + SESSION_MODE  -> confirmHtmlPath
    //    - Student + Stopped       -> Idle notice
    void addSmartRootRoute(const char* confirmHtmlPath, const char* enrollHtmlPath, const char* adminHtmlPath) {
        String cPath = confirmHtmlPath;
        String ePath = enrollHtmlPath;
        String aPath = adminHtmlPath;

        server.on("/", HTTP_GET, [this, cPath, ePath, aPath](AsyncWebServerRequest* request) {
            if (this->isClientAdmin(request->client()->remoteIP())) {
                if (LittleFS.exists(aPath)) {
                    request->send(LittleFS, aPath, "text/html");
                } else {
                    request->send(404, "text/plain", "Admin page not found: " + aPath);
                }
                return;
            }

            if (!this->adminLogger) {
                request->send(503, "text/plain", "System not initialized");
                return;
            }

            SystemMode currentMode = this->adminLogger->getMode();

            if (currentMode == EDIT_MODE) {
                if (LittleFS.exists(ePath)) {
                    request->send(LittleFS, ePath, "text/html");
                } else {
                    request->send(404, "text/plain", "Enroll page not found: " + ePath);
                }
            } else if (currentMode == SESSION_MODE) {
                if (LittleFS.exists(cPath)) {
                    request->send(LittleFS, cPath, "text/html");
                } else {
                    request->send(404, "text/plain", "Confirmation page not found: " + cPath);
                }
            } else {
                request->send(200, "text/html",
                    "<!DOCTYPE html><html><body style='background:#0d0f14;color:#e6edf3;"
                    "font-family:sans-serif;display:flex;justify-content:center;align-items:center;"
                    "height:100vh;margin:0;'><h3>No active session. Please wait for your instructor.</h3></body></html>");
            }
        });

        if (enable_debug) {
            Serial.printf("[WIFI] Smart Root linked: / -> %s (Start) | %s (Enroll) | %s (Admin)\n",
                          confirmHtmlPath, enrollHtmlPath, adminHtmlPath);
        }
    }

    // 4. Protected route: Requires Admin username & password if accessed directly
    void addProtectedRoute(const char* uri, const char* htmlFilePath) {
        String path = htmlFilePath;

        server.on(uri, HTTP_GET, [this, path](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;
            if (LittleFS.exists(path)) {
                request->send(LittleFS, path, "text/html");
            } else {
                request->send(404, "text/plain", "Page not found: " + path);
            }
        });

        if (enable_debug) {
            Serial.printf("[WIFI] Protected route linked: %s -> %s\n", uri, htmlFilePath);
        }
    }

    // 5. Register all Admin & Student REST API endpoints
    void registerApiRoutes() {
        // STUDENT SELF-ENROLL: POST /api/student/enroll (name, roll)
        server.on("/api/student/enroll", HTTP_POST, [this](AsyncWebServerRequest* request) {
            if (!this->adminLogger || this->adminLogger->getMode() != EDIT_MODE) {
                request->send(403, "text/plain", "Enrollment is currently closed.");
                return;
            }

            const ClassRecord* active = this->adminLogger->getActiveClass();
            if (!active) {
                request->send(400, "text/plain", "No active class selected.");
                return;
            }

            char name[32], roll[10], mac[18];
            uint16_t clientAid = 0;
            if (!this->getParam(request, "name", name, sizeof(name)) ||
                !this->getParam(request, "roll", roll, sizeof(roll))) {
                request->send(400, "text/plain", "Missing name or roll number.");
                return;
            }

            if (!this->getClientMac(request->client()->remoteIP(), mac, sizeof(mac), &clientAid)) {
                request->send(500, "text/plain", "Could not detect device MAC.");
                return;
            }

            // Single atomic flash write: adds student (if new) and sets active class bit
            if (this->adminLogger->addAndEnrollStudent(name, roll, mac, active->classCode)) {
                this->adminLogger->notifyStudentEnrolled(name, roll);
                request->send(200, "text/plain", "Enrolled successfully! Disconnecting shortly...");

                // Free the AP slot 3 seconds later (never kick the Admin device)
                if (!this->adminLogger->isAdminMac(mac) && clientAid != 0) {
                    this->scheduleKick(clientAid, 3000);
                }
            } else {
                request->send(409, "text/plain", "Enrollment failed (roll/MAC conflict or DB full).");
            }
        });

        // TAB 1-5 Dropdowns & Bitmask Map: GET /api/classes
        server.on("/api/classes", HTTP_GET, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            ClassRecord list[MAX_CLASSES];
            size_t count = this->adminLogger->getClasses(list, MAX_CLASSES);

            AsyncResponseStream* response = request->beginResponseStream("application/json");
            response->print("[");
            for (size_t i = 0; i < count; i++) {
                if (i > 0) response->print(",");
                response->printf("{\"code\":\"%s\",\"name\":\"%s\",\"active\":%s,\"bit\":%u}",
                                 list[i].classCode,
                                 list[i].className,
                                 list[i].isActive ? "true" : "false",
                                 list[i].classBit);
            }
            response->print("]");
            request->send(response);
        });

        // TAB 5: GET /api/students -> streams all students with their 32-bit classMask
        server.on("/api/students", HTTP_GET, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            size_t count = this->adminLogger->getStudentCount();
            AsyncResponseStream* response = request->beginResponseStream("application/json");
            response->print("[");

            Student s;
            bool first = true;
            for (size_t i = 0; i < count; i++) {
                if (this->adminLogger->getStudentAt(i, s)) {
                    if (!first) response->print(",");
                    first = false;
                    response->printf("{\"roll\":\"%s\",\"name\":\"%s\",\"mac\":\"%s\",\"mask\":%lu}",
                                     s.rollNumber,
                                     s.name,
                                     s.macAddress,
                                     static_cast<unsigned long>(s.classMask));
                }
            }
            response->print("]");
            request->send(response);
        });

        // TAB 1: POST /api/session/control (code, action="start" | "enroll" | "stop")
        server.on("/api/session/control", HTTP_POST, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            char code[16] = {0};
            char action[12] = {0};
            if (!this->getParam(request, "action", action, sizeof(action))) {
                request->send(400, "text/plain", "Missing action");
                return;
            }

            if (strcasecmp(action, "stop") == 0) {
                const ClassRecord* active = this->adminLogger->getActiveClass();
                if (active) {
                    this->adminLogger->setClassStatus(active->classCode, false);
                }
                this->adminLogger->setMode(VERIFY_MODE);
                request->send(200, "text/plain", "Session stopped");
                return;
            }

            if (!this->getParam(request, "code", code, sizeof(code))) {
                request->send(400, "text/plain", "Missing class code");
                return;
            }

            if (strcasecmp(action, "start") == 0) {
                bool cleared = false;
                if (!this->adminLogger->startAttendanceSession(code, cleared)) {
                    request->send(404, "text/plain", "Class not found");
                    return;
                }
                request->send(200, "text/plain",
                              cleared ? "Attendance started (previous class MACs cleared)"
                                      : "Attendance started");
            } else if (strcasecmp(action, "enroll") == 0) {
                if (!this->adminLogger->setClassStatus(code, true)) {
                    request->send(404, "text/plain", "Class not found");
                    return;
                }
                this->adminLogger->resetEnrollStatus();
                this->adminLogger->setMode(EDIT_MODE); // EDIT_MODE = Enroll (kick only after submit)
                request->send(200, "text/plain", "Enroll mode started");
            } else {
                request->send(400, "text/plain", "Invalid action");
            }
        });

        // TAB 1 Notification: GET /api/enroll/status
        server.on("/api/enroll/status", HTTP_GET, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            char lastStudent[48];
            size_t count = 0;
            bool added = this->adminLogger->getEnrollStatus(lastStudent, sizeof(lastStudent), count);

            char buf[128];
            snprintf(buf, sizeof(buf),
                     "{\"added\":%s,\"lastStudent\":\"%s\",\"count\":%u}",
                     added ? "true" : "false",
                     lastStudent,
                     static_cast<unsigned>(count));
            request->send(200, "application/json", buf);
        });

        // TAB 2: POST /api/class/add (name, code, start, end)
        server.on("/api/class/add", HTTP_POST, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            char name[32], code[16], start[8], end[8];
            if (!this->getParam(request, "name",  name,  sizeof(name))  ||
                !this->getParam(request, "code",  code,  sizeof(code))  ||
                !this->getParam(request, "start", start, sizeof(start)) ||
                !this->getParam(request, "end",   end,   sizeof(end))) {
                request->send(400, "text/plain", "Missing name, code, start, or end");
                return;
            }

            if (this->adminLogger->addClass(name, start, end, code, false)) {
                request->send(201, "text/plain", "Class created");
            } else {
                request->send(409, "text/plain", "Duplicate class code or 32-class limit reached");
            }
        });

        // TAB 3: POST /api/class/delete (code)
        server.on("/api/class/delete", HTTP_POST, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            char code[16];
            if (!this->getParam(request, "code", code, sizeof(code))) {
                request->send(400, "text/plain", "Missing class code");
                return;
            }

            if (this->adminLogger->deleteClass(code)) {
                request->send(200, "text/plain", "Class deleted");
            } else {
                request->send(404, "text/plain", "Class not found");
            }
        });

        // TAB 4: GET /api/export?code=CS101&date=2026-11-29
        server.on("/api/export", HTTP_GET, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            if (!request->hasParam("code") || !request->hasParam("date")) {
                request->send(400, "text/plain", "Missing code or date");
                return;
            }

            char code[16] = {0};
            char date[16] = {0};
            strncpy(code, request->getParam("code")->value().c_str(), sizeof(code) - 1);
            strncpy(date, request->getParam("date")->value().c_str(), sizeof(date) - 1);

            char filePath[64];
            if (!this->adminLogger->generateAttendanceCSV(code, date, filePath, sizeof(filePath))) {
                request->send(404, "text/plain", "Class not found or CSV write failed");
                return;
            }

            // Stream file directly from LittleFS as a forced download
            request->send(LittleFS, filePath, "text/csv", true);
        });

        // Utility: GET /api/status
        server.on("/api/status", HTTP_GET, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            const ClassRecord* active = this->adminLogger->getActiveClass();
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "{\"mode\":%d,\"captured\":%u,\"activeClass\":\"%s\"}",
                     static_cast<int>(this->adminLogger->getMode()),
                     static_cast<unsigned>(this->adminLogger->getCapturedCount()),
                     active ? active->classCode : "NONE");
            request->send(200, "application/json", buf);
        });

        // Utility: POST /api/clear
        server.on("/api/clear", HTTP_POST, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            this->adminLogger->clearCapturedMacs();
            request->send(200, "text/plain", "Captured MACs cleared");
        });

        // Utility: POST /api/verify
        server.on("/api/verify", HTTP_POST, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            size_t present = this->adminLogger->verifyAttendance();
            char buf[64];
            snprintf(buf, sizeof(buf), "Verified: %u enrolled students present", static_cast<unsigned>(present));
            request->send(200, "text/plain", buf);
        });

        // Utility: POST /api/student/add (name, roll, mac)
        server.on("/api/student/add", HTTP_POST, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            char name[32], roll[10], mac[18];
            if (!this->getParam(request, "name", name, sizeof(name)) ||
                !this->getParam(request, "roll", roll, sizeof(roll)) ||
                !this->getParam(request, "mac",  mac,  sizeof(mac))) {
                request->send(400, "text/plain", "Missing name, roll, or mac");
                return;
            }
            if (this->adminLogger->addStudent(name, roll, mac)) {
                request->send(201, "text/plain", "Student added");
            } else {
                request->send(409, "text/plain", "Duplicate or DB full");
            }
        });

        // Utility: POST /api/link (roll, code)
        server.on("/api/link", HTTP_POST, [this](AsyncWebServerRequest* request) {
            if (!this->isAdminAuthorized(request)) return;

            char roll[10], code[16];
            if (!this->getParam(request, "roll", roll, sizeof(roll)) ||
                !this->getParam(request, "code", code, sizeof(code))) {
                request->send(400, "text/plain", "Missing roll or class code");
                return;
            }
            if (this->adminLogger->linkStudentAndClass(roll, code)) {
                request->send(200, "text/plain", "Student enrolled in class");
            } else {
                request->send(404, "text/plain", "Student or class not found");
            }
        });

        if (enable_debug) {
            Serial.println("[WIFI] REST API routes registered.");
        }
    }

    AsyncWebServer& getServer() {
        return server;
    }

    // 6. Start Open Soft-AP, Captive Portal DNS, MAC capture, and Web Server
    bool begin(const char* ssid, const char* password = nullptr, int maxConnections = MAX_AP_STATIONS) {
        if (!LittleFS.begin(true)) {
            if (enable_debug) Serial.println("[WIFI] LittleFS mount failed.");
            return false;
        }

        WiFi.mode(WIFI_AP);

        WiFi.onEvent([this](WiFiEvent_t event, WiFiEventInfo_t info) {
            if (event == ARDUINO_EVENT_WIFI_AP_STACONNECTED) {
                this->handleStationConnected(info.wifi_ap_staconnected.mac,
                                             info.wifi_ap_staconnected.aid);
            } else if (event == ARDUINO_EVENT_WIFI_AP_STADISCONNECTED) {
                this->cancelKick(info.wifi_ap_stadisconnected.aid);
            }
        });

        bool apOk = WiFi.softAP(ssid, password, 1, 0, maxConnections);
        if (!apOk) {
            if (enable_debug) Serial.println("[WIFI] Failed to start Soft-AP.");
            return false;
        }

        // Start DNS server: resolve all domains (*) to the ESP32-S3 AP IP
        dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
        dnsServer.start(53, "*", WiFi.softAPIP());

        // Captive portal catch-all: redirect OS probes (/generate_204, /hotspot-detect.html, etc.) to "/"
        server.onNotFound([](AsyncWebServerRequest* request) {
            request->redirect("http://" + WiFi.softAPIP().toString() + "/");
        });

        server.begin();

        if (enable_debug) {
            Serial.printf("[WIFI] AP + Captive Portal Started: %s | IP: %s\n",
                          ssid, WiFi.softAPIP().toString().c_str());
        }
        return true;
    }

    // 7. Call this inside Arduino loop() to process DNS and auto-disconnect timers
    void loop() {
        dnsServer.processNextRequest();

        if (!adminLogger) return;
        SystemMode currentMode = adminLogger->getMode();
        if (currentMode != SESSION_MODE && currentMode != EDIT_MODE) return;

        unsigned long now = millis();
        uint16_t aidToKick = 0;

        portENTER_CRITICAL(&kickMux);
        for (size_t i = 0; i < MAX_AP_STATIONS; i++) {
            if (kickQueue[i].active && static_cast<long>(now - kickQueue[i].kickAtMs) >= 0) {
                aidToKick = kickQueue[i].aid;
                kickQueue[i].active = false;
                break;
            }
        }
        portEXIT_CRITICAL(&kickMux);

        if (aidToKick != 0) {
            esp_wifi_deauth_sta(aidToKick);
            if (enable_debug) {
                Serial.printf("[WIFI] Auto-disconnected station AID %u to free AP slot.\n", aidToKick);
            }
        }
    }
};