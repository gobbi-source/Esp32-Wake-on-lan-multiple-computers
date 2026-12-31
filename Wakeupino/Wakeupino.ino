// Wake-on-LAN su ESP32: pannello "advance" + pagina "setting".
//
// Creare credentials.h (vedi credentials.h.example) con:
// SSID, PASSWORDSSID, SSIDEM, PASSWORDEM, SETTINGPASSWORD, WEBSITEBASE

#include <WiFi.h>
#include <WiFiUdp.h>
#include <WebServer.h>
//#include <ESPmDNS.h> // if want have name local, local dns remove comment block of /*//MDNS
#include <Preferences.h>
#include "ping/ping_sock.h"
#include "credentials.h"

// ---------------------------------------------------------------- Costanti

const char *VERSION = "V 1.0.2";

const int LED_PIN = 2;
const uint16_t WEB_PORT = 22132;
const uint16_t WOL_PORT = 9;
const uint16_t DEFAULT_LOG_SERVER_PORT = 5140;
const int MAX_DEVICES = 8;

const unsigned long WIFI_TIMEOUT_MS = 20000;              // attesa per ogni rete
const unsigned long WIFI_RESTART_MS = 10UL * 60 * 1000;   // offline troppo a lungo: riavvio
const unsigned long WAKE_COOLDOWN_MS = 5000;              // minimo tra due invii
const unsigned long PING_TIMEOUT_MS = 1000;

const IPAddress DEFAULT_PROXY_IP(192, 168, 1, 100);   // PC con Caddy (reverse proxy)

// ---------------------------------------------------------------- Stato

struct Device {
  String name;
  String mac;
  String ip;   // serve solo per il pallino di stato, può essere vuoto
};

struct PingState {
  volatile bool online;
  volatile bool done;
};

// Valori iniziali: dopo il primo salvataggio da "setting" valgono quelli salvati
Device devices[MAX_DEVICES] = {
  { "Server 2026", "68:1D:EF:67:41:EE", "192.168.1.22" },
  { "PC di casa",  "9C:6B:00:15:27:15", "192.168.1.100" },
  { "Server CIV5", "00:26:2D:8F:F3:1B", "192.168.1.94" }
};

bool logToServer = false;
IPAddress logServerIp(192, 168, 1, 22);
uint16_t logServerPort = DEFAULT_LOG_SERVER_PORT;
IPAddress proxyIp = DEFAULT_PROXY_IP;

WebServer server(WEB_PORT);
WiFiUDP wolUdp;
WiFiUDP logUdp;
Preferences preferences;

unsigned long offlineSince = 0;
unsigned long lastWake = 0;
int wrongPasswordCount = 0;

// ---------------------------------------------------------------- Log

void Log(const String &message) {
  Serial.println(message);

  if (logToServer && WiFi.status() == WL_CONNECTED) {
    logUdp.beginPacket(logServerIp, logServerPort);
    logUdp.print(message);
    logUdp.endPacket();
  }
}

// ---------------------------------------------------------------- Impostazioni salvate

void LoadSettings() {
  preferences.begin("wol", false);

  if (preferences.getBool("saved", false)) {
    for (int i = 0; i < MAX_DEVICES; i++) {
      String index = String(i);
      devices[i].name = preferences.getString(("name" + index).c_str(), "");
      devices[i].mac = preferences.getString(("mac" + index).c_str(), "");
      devices[i].ip = preferences.getString(("ip" + index).c_str(), "");
    }

    logToServer = preferences.getBool("logOn", false);
    logServerIp.fromString(preferences.getString("logIp", logServerIp.toString()));
    logServerPort = preferences.getUInt("logPort", DEFAULT_LOG_SERVER_PORT);
    proxyIp.fromString(preferences.getString("proxyIp", DEFAULT_PROXY_IP.toString()));
  }

  preferences.end();
}

void SaveSettings() {
  preferences.begin("wol", false);

  for (int i = 0; i < MAX_DEVICES; i++) {
    String index = String(i);
    preferences.putString(("name" + index).c_str(), devices[i].name);
    preferences.putString(("mac" + index).c_str(), devices[i].mac);
    preferences.putString(("ip" + index).c_str(), devices[i].ip);
  }

  preferences.putBool("logOn", logToServer);
  preferences.putString("logIp", logServerIp.toString());
  preferences.putUInt("logPort", logServerPort);
  preferences.putString("proxyIp", proxyIp.toString());
  preferences.putBool("saved", true);

  preferences.end();
}

// ---------------------------------------------------------------- Wi-Fi

bool ConnectTo(const char *ssid, const char *password) {
  Serial.println("Connecting to " + String(ssid) + "...");
  WiFi.disconnect();
  WiFi.begin(ssid, password);

  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < WIFI_TIMEOUT_MS) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();

  return WiFi.status() == WL_CONNECTED;
}

// Prova la rete principale e poi quella di emergenza
void ConnectWifi() {
  bool connected = ConnectTo(SSID, PASSWORDSSID);
  if (!connected && String(SSIDEM).length() > 0) {
    connected = ConnectTo(SSIDEM, PASSWORDEM);
  }

  if (connected) {
    digitalWrite(LED_PIN, LOW);
    Log("Connected, IP: " + WiFi.localIP().toString());
    /*//MDNS
    MDNS.begin(wakeupino);//wakeupino.local:webport
    Log("Connected, DNS local: " + wakeupino + ".local");
    ----MDNS END
    */
  } else {
    digitalWrite(LED_PIN, HIGH);
    Serial.println("Wi-Fi connection failed");
  }
}

void CheckWifi() {
  if (WiFi.status() == WL_CONNECTED) {
    digitalWrite(LED_PIN, LOW);
    offlineSince = 0;
    return;
  }

  digitalWrite(LED_PIN, HIGH);

  if (offlineSince == 0) {
    offlineSince = millis();
  }

  ConnectWifi();

  if (WiFi.status() != WL_CONNECTED && millis() - offlineSince > WIFI_RESTART_MS) {
    Serial.println("Offline for too long, restarting");
    ESP.restart();
  }
}

// ---------------------------------------------------------------- Wake-on-LAN

bool ParseMac(String text, uint8_t mac[6]) {
  text.trim();
  text.replace('-', ':');

  unsigned int values[6];
  char extra;
  int found = sscanf(text.c_str(), "%x:%x:%x:%x:%x:%x%c",
                     &values[0], &values[1], &values[2],
                     &values[3], &values[4], &values[5],
                     &extra);
  if (found != 6) {
    return false;
  }

  for (int i = 0; i < 6; i++) {
    if (values[i] > 255) {
      return false;
    }
    mac[i] = values[i];
  }

  return true;
}

String FormatMac(const uint8_t mac[6]) {
  char buffer[18];
  snprintf(buffer, sizeof(buffer), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buffer);
}

void SendMagicPacket(const uint8_t mac[6], IPAddress broadcastIp) {
  uint8_t packet[102];
  memset(packet, 0xFF, 6);

  for (int i = 0; i < 16; i++) {
    memcpy(&packet[6 + i * 6], mac, 6);
  }

  wolUdp.beginPacket(broadcastIp, WOL_PORT);
  wolUdp.write(packet, sizeof(packet));
  wolUdp.endPacket();
}

// ---------------------------------------------------------------- Ping (uno alla volta)

void OnPingSuccess(esp_ping_handle_t handle, void *args) {
  static_cast<PingState *>(args)->online = true;
}

void OnPingEnd(esp_ping_handle_t handle, void *args) {
  static_cast<PingState *>(args)->done = true;
}

bool PingDevice(const String &address) {
  static PingState state;

  IPAddress ip;
  if (!ip.fromString(address)) {
    return false;
  }

  esp_ping_config_t config = ESP_PING_DEFAULT_CONFIG();
  ipaddr_aton(address.c_str(), &config.target_addr);
  config.count = 1;
  config.timeout_ms = PING_TIMEOUT_MS;
  config.interval_ms = 10;

  esp_ping_callbacks_t callbacks = {};
  callbacks.cb_args = &state;
  callbacks.on_ping_success = OnPingSuccess;
  callbacks.on_ping_end = OnPingEnd;

  esp_ping_handle_t session = NULL;
  if (esp_ping_new_session(&config, &callbacks, &session) != ESP_OK) {
    return false;
  }

  state.online = false;
  state.done = false;
  esp_ping_start(session);

  unsigned long start = millis();
  while (!state.done && millis() - start < PING_TIMEOUT_MS + 500) {
    delay(10);
  }

  esp_ping_stop(session);
  esp_ping_delete_session(session);
  return state.online;
}

// ---------------------------------------------------------------- Accesso

bool IsFromProxy() {
  return server.client().remoteIP() == proxyIp;
}

bool IsFromLocalNet() {
  IPAddress remoteIp = server.client().remoteIP();
  IPAddress localIp = WiFi.localIP();

  return remoteIp[0] == localIp[0] &&
         remoteIp[1] == localIp[1] &&
         remoteIp[2] == localIp[2];
}

// IP del client: dietro il proxy lo leggo dagli header (usato solo nei log)
String GetClientIp() {
  String forwarded = server.header("X-Forwarded-For");
  if (forwarded.length() == 0) {
    forwarded = server.header("X-Real-IP");
  }
  if (forwarded.length() == 0) {
    return server.client().remoteIP().toString();
  }

  int comma = forwarded.indexOf(',');
  if (comma >= 0) {
    forwarded = forwarded.substring(0, comma);
  }
  forwarded.trim();
  return forwarded;
}

// Se non arriva dal proxy o dalla rete locale risponde errore e ritorna false
bool CheckAccess() {
  if (IsFromProxy() || IsFromLocalNet()) {
    return true;
  }

  Log("Access denied from " + server.client().remoteIP().toString() + " uri " + server.uri());
  server.send(403, "text/plain", "accesso negato connessione non sicura");
  return false;
}

// ---------------------------------------------------------------- HTML comune

String HtmlEscape(String text) {
  text.replace("&", "&amp;");
  text.replace("<", "&lt;");
  text.replace(">", "&gt;");
  text.replace("\"", "&quot;");
  text.replace("'", "&#39;");
  return text;
}

String PageUrl(const char *page) {
  if (IsFromProxy()) {
    return String(WEBSITEBASE) + "" + page;
  }
  return String("/") + page;
}

String ActionUrl() {
  if (IsFromProxy()) {
    return String(WEBSITEBASE) + "esp32/action";
  }
  return "/esp32/action";
}

String GetPageHead(const char *title) {
  String page = R"rawliteral(<!DOCTYPE html>
<html lang='it'>
<head>
<meta charset='UTF-8'>
<meta name='viewport' content='width=device-width, initial-scale=1'>
<style>
  * { box-sizing: border-box; }
  body { font-family: Arial, sans-serif; background: #181818; color: #eee; margin: 0; padding: 25px 15px; }
  main { max-width: 420px; margin: 0 auto; }
  h2, h3 { text-align: center; }
  a { color: #64B5F6; }
  .card { background: #292929; border-radius: 8px; padding: 12px; margin: 12px 0; }
  .row { display: flex; align-items: center; gap: 12px; }
  .info { flex: 1; min-width: 0; }
  .info small { display: block; color: #aaa; margin-top: 4px; }
  .dot { flex: none; width: 14px; height: 14px; border-radius: 50%; background: #666; }
  .dot.on { background: #4CAF50; box-shadow: 0 0 8px #4CAF50; }
  .dot.off { background: #F44336; box-shadow: 0 0 8px #F44336; }
  .dot.wait { animation: pulse .8s ease-in-out infinite alternate; }
  @keyframes pulse { to { opacity: .25; } }
  input { width: 100%; padding: 12px; margin: 5px 0; border: 1px solid #555; border-radius: 5px; background: #181818; color: #fff; }
  input[type=checkbox] { width: auto; margin-right: 8px; }
  button, .btn { display: inline-block; padding: 12px 18px; border: 0; border-radius: 5px; background: #4CAF50; color: #fff; font-weight: bold; text-decoration: none; cursor: pointer; }
  button { width: 100%; margin-top: 8px; }
  footer { text-align: center; color: #888; margin-top: 20px; }
</style>
)rawliteral";

  page += "<title>" + String(title) + "</title>";
  page += "</head><body><main>";
  page += "<h2>" + String(title) + "</h2>";
  return page;
}

String GetPageEnd() {
  return "</main></body></html>";
}

void SendPage(int code, const String &page) {
  server.send(code, "text/html", page);
}

// Esito di un comando, con link per tornare al pannello
void SendResult(int code, const String &message) {
  String page = GetPageHead("Wake-on-LAN");
  page += "<div class='card'>" + HtmlEscape(message) + "</div>";
  page += "<p><a class='btn' href='" + PageUrl("advanced") + "'>Indietro</a></p>";
  page += GetPageEnd();
  SendPage(code, page);
}

// ---------------------------------------------------------------- Pagina advance

String GetDeviceCard(const Device &device, int id) {
  String dot = "<span class='dot'></span>";
  if (device.ip.length() > 0) {
    dot = "<span class='dot wait' data-id='" + String(id) + "' title='Controllo in corso'></span>";
  }

  String link = ActionUrl() + "?cmd=wakeon%7C" + device.mac;

  String card = "<div class='card row'>";
  card += dot;
  card += "<div class='info'>";
  card += "<b>" + HtmlEscape(device.name) + "</b>";
  card += "<small>" + HtmlEscape(device.mac + "  " + device.ip) + "</small>";
  card += "</div>";
  card += "<a class='btn' href='" + HtmlEscape(link) + "'>Wake Up</a>";
  card += "</div>";
  return card;
}

String GetCustomWakeForm() {
  String form = "<div class='card'>";
  form += "<h3>Wake-on-LAN Manual</h3>";
  form += "<form data-url='" + ActionUrl() + "' onsubmit=\"";
  form += "location.href = this.dataset.url + '?cmd=' + ";
  form += "encodeURIComponent('wakeon|' + this.mac.value + '|' + this.ip.value); ";
  form += "return false;\">";
  form += "<input name='mac' placeholder='MAC: C4:17:FE:D7:A7:17' required>";
  form += "<input name='ip' placeholder='IP broadcast (opzional)'>";
  form += "<button type='submit'>Invia Magic Packet</button>";
  form += "</form>";
  form += "</div>";
  return form;
}

String GetStatusScript() {
  // percorso senza dominio: la richiesta va allo stesso indirizzo da cui è aperta la pagina
  String url = IsFromProxy() ? "/esp32/advstatus" : "/advstatus";
  String script = "<script>const statusUrl = '" + url + "';";
  script += R"rawliteral(
async function updateStatus() {
  if (!document.hidden) {
    for (const dot of document.querySelectorAll('.dot[data-id]')) {
      try {
        const response = await fetch(statusUrl + '?id=' + dot.dataset.id,
          { cache: 'no-store', signal: AbortSignal.timeout(10000) });
        if (!response.ok) throw new Error(response.status);
        const online = (await response.text()) === '1';
        dot.className = online ? 'dot on' : 'dot off';
        dot.title = online ? 'Acceso' : 'Spento';
      } catch (error) {
        dot.className = 'dot';
        dot.title = 'Nessuna risposta';
      }
    }
  }
  //setTimeout(updateStatus, 10000);
}
updateStatus();
</script>
)rawliteral";
  return script;
}

void HandleAdvStatus() {
  int id = server.hasArg("id") ? server.arg("id").toInt() : -1;
  if (id < 0 || id >= MAX_DEVICES || devices[id].mac.length() == 0) {
    server.send(400, "text/plain", "id non valido");
    return;
  }

  bool online = PingDevice(devices[id].ip);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "text/plain", online ? "1" : "0");
}

void HandleAdvance() {
  String page = GetPageHead("Wake-on-LAN");

  for (int i = 0; i < MAX_DEVICES; i++) {
    if (devices[i].mac.length() > 0) {
      page += GetDeviceCard(devices[i], i);
    }
  }

  page += GetCustomWakeForm();
  page += "<footer>";
  page += "<a href='" + PageUrl("setting") + "'>Setting</a>";
  page += "<p>" + String(VERSION) + "</p>";
  page += "</footer>";
  page += GetStatusScript();
  page += GetPageEnd();

  SendPage(200, page);
  Log("Advance panel opened by " + GetClientIp());
}

// ---------------------------------------------------------------- Comando wake

void HandleAction() {
  String action = server.arg("cmd");

  if (action.startsWith("wakeon|")) {
    // formato: wakeon|MAC|IP_BROADCAST (l'IP è opzionale)
    int firstSeparator = action.indexOf('|');
    int secondSeparator = action.indexOf('|', firstSeparator + 1);
    String macText = action.substring(firstSeparator + 1);
    String ipText = "";
    if (secondSeparator >= 0) {
      macText = action.substring(firstSeparator + 1, secondSeparator);
      ipText = action.substring(secondSeparator + 1);
      ipText.trim();
    }

    uint8_t mac[6];
    if (!ParseMac(macText, mac)) {
      SendResult(400, "MAC address errato");
      return;
    }

    IPAddress broadcastIp = WiFi.broadcastIP();
    if (ipText.length() > 0 && !broadcastIp.fromString(ipText)) {
      SendResult(400, "Indirizzo IP errato");
      return;
    }

    if (lastWake != 0 && millis() - lastWake < WAKE_COOLDOWN_MS) {
      SendResult(429, "Troppo presto, riprova tra qualche secondo");
      return;
    }
    lastWake = millis();

    for (int i = 0; i < 3; i++) {
      SendMagicPacket(mac, broadcastIp);
      delay(10);
    }

    Log("Magic packet sent to " + FormatMac(mac) + " via " + broadcastIp.toString() + " requested by " + GetClientIp());
    SendResult(200, "Magic packet inviato a " + FormatMac(mac));
  } else {
    SendResult(400, "Comando non valido");
  }
}

// ---------------------------------------------------------------- Pagina setting

String GetLoginPage(const String &message) {
  String page = GetPageHead("Setting");

  if (message.length() > 0) {
    page += "<div class='card'>" + HtmlEscape(message) + "</div>";
  }

  page += "<form method='POST' class='card'>";
  page += "<input type='password' name='pwd' placeholder='Password' required autofocus>";
  page += "<button type='submit'>Entra</button>";
  page += "</form>";
  page += GetPageEnd();
  return page;
}

String GetTextInput(const String &name, const char *placeholder, const String &value) {
  return "<input name='" + name + "' placeholder='" + placeholder + "' value='" + HtmlEscape(value) + "'>";
}

String GetSettingPage(const String &password,
                      const String &message,
                      const Device list[MAX_DEVICES],
                      bool logEnabled,
                      const String &logIp,
                      uint16_t logPort,
                      const String &proxyIpText) {
  String page = GetPageHead("Setting");

  if (message.length() > 0) {
    page += "<div class='card'>" + HtmlEscape(message) + "</div>";
  }

  page += "<form method='POST'>";
  page += "<input type='hidden' name='pwd' value='" + HtmlEscape(password) + "'>";
  page += "<input type='hidden' name='save' value='1'>";

  for (int i = 0; i < MAX_DEVICES; i++) {
    String index = String(i);
    page += "<div class='card'>";
    page += "<b>Dispositivo " + String(i + 1) + "</b>";
    page += GetTextInput("name" + index, "Nome", list[i].name);
    page += GetTextInput("mac" + index, "MAC (vuoto = non usato)", list[i].mac);
    page += GetTextInput("ip" + index, "IP per il pallino di stato (opzionale)", list[i].ip);
    page += "</div>";
  }

  page += "<div class='card'>";
  page += "<label><input type='checkbox' name='logOn' value='1'";
  page += logEnabled ? " checked" : "";
  page += ">Write the logs to the remote server</label>";
  page += GetTextInput("logIp", "Log server IP", logIp);
  page += GetTextInput("logPort", "Log server port", String(logPort));
  page += GetTextInput("proxyIp", "Proxy IP (default 192.168.1.100)", proxyIpText);
  page += "</div>";

  page += "<button type='submit'>Salva</button>";
  page += "</form>";
  page += "<footer><a href='" + PageUrl("advanced") + "'>Torna al pannello</a></footer>";
  page += GetPageEnd();
  return page;
}

void HandleSetting() {
  if (!server.hasArg("pwd")) {
    SendPage(200, GetLoginPage(""));
    return;
  }

  String password = server.arg("pwd");
  if (password != String(SETTINGPASSWORD)) {
    Log("Wrong setting password from " + GetClientIp());
    wrongPasswordCount++;
    delay(1000 * min(wrongPasswordCount, 7));   // rallenta i tentativi a forza bruta
    SendPage(403, GetLoginPage("Password errata"));
    return;
  }
  wrongPasswordCount = 0;

  if (!server.hasArg("save")) {
    SendPage(200, GetSettingPage(password, "", devices, logToServer, logServerIp.toString(), logServerPort, proxyIp.toString()));
    return;
  }

  // Leggo il modulo in una copia: salvo solo se è tutto valido
  Device newDevices[MAX_DEVICES];
  String errors = "";

  for (int i = 0; i < MAX_DEVICES; i++) {
    String index = String(i);
    Device &device = newDevices[i];

    device.name = server.arg("name" + index);
    device.mac = server.arg("mac" + index);
    device.ip = server.arg("ip" + index);
    device.name.trim();
    device.mac.trim();
    device.ip.trim();

    if (device.mac.length() == 0) {
      continue;
    }

    uint8_t mac[6];
    if (ParseMac(device.mac, mac)) {
      device.mac = FormatMac(mac);
    } else {
      errors += "Incorrect MAC address on the device " + String(i + 1) + ". ";
    }

    IPAddress ip;
    if (device.ip.length() > 0 && !ip.fromString(device.ip)) {
      errors += "Incorrect IP on the device " + String(i + 1) + ". ";
    }

    if (device.name.length() == 0) {
      device.name = "Device " + String(i + 1);
    }
  }

  bool newLogEnabled = server.hasArg("logOn");
  IPAddress newLogIp;
  if (!newLogIp.fromString(server.arg("logIp"))) {
    errors += "Incorrect log server IP.";
  }

  String logPortText = server.arg("logPort");
  logPortText.trim();
  long newLogPort = logPortText.toInt();
  if (logPortText.length() == 0 || newLogPort < 1 || newLogPort > 65535) {
    errors += "Incorrect log server port. ";
  }

  String proxyIpText = server.arg("proxyIp");
  proxyIpText.trim();
  IPAddress newProxyIp;
  if (!newProxyIp.fromString(proxyIpText)) {
    errors += "Incorrect IP proxy. ";
  }

  if (errors.length() > 0) {
    SendPage(400, GetSettingPage(password, "Non salvato: " + errors, newDevices, newLogEnabled, server.arg("logIp"), (uint16_t)newLogPort, proxyIpText));
    return;
  }

  for (int i = 0; i < MAX_DEVICES; i++) {
    devices[i] = newDevices[i];
  }
  logToServer = newLogEnabled;
  logServerIp = newLogIp;
  logServerPort = (uint16_t)newLogPort;
  proxyIp = newProxyIp;
  SaveSettings();

  Log("Settings updated by " + GetClientIp());
  SendPage(200, GetSettingPage(password, "Salvato", devices, logToServer, logServerIp.toString(), logServerPort, proxyIp.toString()));
}

// ---------------------------------------------------------------- Rotte

void SetupRoutes() {
  const char *headerKeys[] = { "X-Forwarded-For", "X-Real-IP" };
  server.collectHeaders(headerKeys, 2);   // va chiamato prima di server.begin()

  server.on("/", []() {
    if (CheckAccess()) {
      HandleAdvance();
    }
  });

  server.on("/esp32", []() {
    if (CheckAccess()) {
      HandleAdvance();
    }
  });

  // advance, advanced ed esp32/action sono senza controllo IP, come prima
  server.on("/advance", HandleAdvance);
  server.on("/advanced", HandleAdvance);
  server.on("/esp32/action", HandleAction);
  server.on("/advstatus", HandleAdvStatus);

  server.on("/action", []() {
    if (CheckAccess()) {
      HandleAction();
    }
  });

  server.on("/setting", []() {
    if (CheckAccess()) {
      HandleSetting();
    }
  });
}

// ---------------------------------------------------------------- Setup e loop

void setup() {
  Serial.begin(9600);
  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, HIGH);

  LoadSettings();
  ConnectWifi();
  SetupRoutes();
  server.begin();

  Log("ESP32 Wake-on-LAN " + String(VERSION) + " started");
  String baseUrl = "http://" + WiFi.localIP().toString() + ":" + String(WEB_PORT);
  Serial.println("Endpoints:");
  Serial.println("  " + baseUrl + "/");
  Serial.println("  " + baseUrl + "/advance");
  Serial.println("  " + baseUrl + "/advanced");
  Serial.println("  " + baseUrl + "/action");
  Serial.println("  " + baseUrl + "/esp32/action");
  Serial.println("  " + baseUrl + "/advstatus");
  Serial.println("  " + baseUrl + "/setting");
}

void loop() {
  CheckWifi();
  server.handleClient();
  delay(10);
}