#include <ESP8266WiFi.h>
#include <PubSubClient.h>

const char *ssid = "";
const char *password = "";
const char *mqtt_server = "";
const char *fw_version = "1.1.0-resin-prep";

const char *status_topic = "d1-mini/status";
const char *cmd_topic = "d1-mini/cmd";
const char *telemetry_topic = "d1-mini/telemetry";

const char *lwt_offline = "offline";
const char *lwt_online = "online";

WiFiClient espClient;
PubSubClient client(espClient);

constexpr unsigned long RECONNECT_INTERVAL_MS = 5000;
constexpr unsigned long STATUS_LOG_INTERVAL_MS = 10000;
constexpr unsigned long TELEMETRY_INTERVAL_MS = 2000;

unsigned long lastReconnectAttempt = 0;
unsigned long lastStatusLogMs = 0;
unsigned long lastTelemetryMs = 0;

bool wasMqttConnected = false;
unsigned long mqttDownStartMs = 0;
unsigned long mqttDowntimeMs = 0;
unsigned long lastRecoveryMs = 0;
unsigned long mqttDisconnectCount = 0;
unsigned long mqttFailCount = 0;
bool everMqttConnected = false;
unsigned long bootMs = 0;
unsigned long initialConnectMs = 0;
unsigned long mqttRecoveryCount = 0;
unsigned long totalRecoveryMs = 0;

String lastCmd = "—";
bool pendingReboot = false;
unsigned long rebootAtMs = 0;

unsigned long currentDowntimeMs(unsigned long now)
{
  unsigned long activeDown = (!client.connected() && mqttDownStartMs > 0) ? (now - mqttDownStartMs) : 0;
  return mqttDowntimeMs + activeDown;
}

unsigned long currentMttrMs()
{
  return (mqttRecoveryCount > 0) ? (totalRecoveryMs / mqttRecoveryCount) : 0;
}

void publishTelemetry(unsigned long now)
{
  if (!client.connected())
  {
    return;
  }

  char payload[320];
  int len = snprintf(
      payload,
      sizeof(payload),
      "{\"ip\":\"%s\",\"rssi\":%d,\"free_heap\":%u,\"heap_frag\":%u,"
      "\"uptime_ms\":%lu,\"last_cmd\":\"%s\",\"fw\":\"%s\","
      "\"disconnects\":%lu,\"recoveries\":%lu,\"fail_count\":%lu,"
      "\"downtime_ms\":%lu,\"last_recovery_ms\":%lu,\"mttr_ms\":%lu}",
      WiFi.localIP().toString().c_str(),
      WiFi.RSSI(),
      ESP.getFreeHeap(),
      ESP.getHeapFragmentation(),
      now - bootMs,
      lastCmd.c_str(),
      fw_version,
      mqttDisconnectCount,
      mqttRecoveryCount,
      mqttFailCount,
      currentDowntimeMs(now),
      lastRecoveryMs,
      currentMttrMs());

  if (len > 0 && len < (int)sizeof(payload))
  {
    client.publish(telemetry_topic, payload, false);
  }
}

void onMqttMessage(char *topic, byte *payload, unsigned int length)
{
  String msg;
  msg.reserve(length);
  for (unsigned int i = 0; i < length; i++)
  {
    msg += (char)payload[i];
  }
  msg.trim();

  // Ігноруємо власне ехо "pong" у d1-mini/cmd
  if (msg.equalsIgnoreCase("pong"))
  {
    return;
  }

  lastCmd = msg;
  Serial.print("\n[MQTT CMD] Received: ");
  Serial.println(msg);

  if (msg.equalsIgnoreCase("ping"))
  {
    client.publish(cmd_topic, "pong", false);
    publishTelemetry(millis());
  }
  else if (msg.equalsIgnoreCase("reboot"))
  {
    pendingReboot = true;
    rebootAtMs = millis() + 200;
    publishTelemetry(millis());
  }
}

void printWifiInfo()
{
  Serial.println();
  Serial.println("=== Wi-Fi Info ===");
  Serial.print("SSID: ");
  Serial.println(WiFi.SSID());
  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());
  Serial.print("RSSI: ");
  Serial.print(WiFi.RSSI());
  Serial.println(" dBm");
  Serial.println("==================");
}

void printResilienceStats(unsigned long now)
{
  Serial.println();
  Serial.println("=== Resilience / MQTT Stats ===");
  Serial.print("Initial connect (ms): ");
  Serial.print(initialConnectMs);
  Serial.print(" | Recoveries: ");
  Serial.print(mqttRecoveryCount);
  Serial.print(" | MTTR (ms): ");
  Serial.println(currentMttrMs());
  Serial.print("MQTT connected: ");
  Serial.print(client.connected() ? "YES" : "NO");
  Serial.print(" | state: ");
  Serial.println(client.state());
  Serial.print("Disconnects: ");
  Serial.print(mqttDisconnectCount);
  Serial.print(" | Failed attempts: ");
  Serial.println(mqttFailCount);
  Serial.print("Total downtime (ms): ");
  Serial.print(currentDowntimeMs(now));
  Serial.print(" | Last recovery (ms): ");
  Serial.println(lastRecoveryMs);
  Serial.println("===============================");
}

boolean reconnect(unsigned long now)
{
  String clientId = "ESP8266Client-" + String(ESP.getChipId(), HEX);
  Serial.print("Connecting MQTT to ");
  Serial.print(mqtt_server);
  Serial.print(" ... ");

  if (client.connect(clientId.c_str(), status_topic, 1, true, lwt_offline))
  {
    Serial.println("OK");
    client.publish(status_topic, lwt_online, true);
    client.subscribe(cmd_topic, 1);

    if (!everMqttConnected)
    {
      everMqttConnected = true;
      initialConnectMs = now - bootMs;
    }
    else if (mqttDownStartMs > 0)
    {
      lastRecoveryMs = now - mqttDownStartMs;
      mqttDowntimeMs += lastRecoveryMs;
      totalRecoveryMs += lastRecoveryMs;
      mqttRecoveryCount++;
      mqttDownStartMs = 0;
    }

    wasMqttConnected = true;
    publishTelemetry(now);
    lastTelemetryMs = now;
    return true;
  }

  mqttFailCount++;
  Serial.print("failed, rc=");
  Serial.println(client.state());
  return false;
}

void handleSerialSimCommands(unsigned long now)
{
  while (Serial.available() > 0)
  {
    char c = (char)Serial.read();
    if (c == 'd')
    {
      Serial.println("\n[SIM] Forcing MQTT disconnect...");
      lastCmd = "sim:disconnect";
      client.disconnect();
    }
    else if (c == 'r')
    {
      printResilienceStats(now);
    }
  }
}

void runLocalFallbackLogic(unsigned long now)
{
  // Вбудований світлодіод Wemos D1 mini (інверсний: LOW = увімкнено):
  // горить постійно, коли MQTT підключено; блимає кожні 500 мс у fallback-режимі без зв'язку.
  if (client.connected())
  {
    digitalWrite(LED_BUILTIN, LOW);
  }
  else
  {
    digitalWrite(LED_BUILTIN, ((now / 500) % 2 == 0) ? LOW : HIGH);
  }
}

void setup()
{
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);

  Serial.begin(115200);
  Serial.println();
  Serial.println("Booting ESP8266 resilience node...");

  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);

  client.setServer(mqtt_server, 1883);
  client.setCallback(onMqttMessage);
  client.setKeepAlive(10);

  bootMs = millis();
}

void loop()
{
  unsigned long now = millis();
  runLocalFallbackLogic(now);
  handleSerialSimCommands(now);

  if (pendingReboot && now >= rebootAtMs)
  {
    Serial.println("\n[CMD] Rebooting ESP8266...");
    delay(100);
    ESP.restart();
  }

  static bool wifiLogged = false;
  if (WiFi.status() != WL_CONNECTED)
  {
    wifiLogged = false;
    return;
  }

  if (!wifiLogged)
  {
    wifiLogged = true;
    printWifiInfo();
    lastStatusLogMs = now;
  }

  if (now - lastStatusLogMs >= STATUS_LOG_INTERVAL_MS)
  {
    lastStatusLogMs = now;
    printResilienceStats(now);
  }

  if (!client.connected())
  {
    if (wasMqttConnected)
    {
      wasMqttConnected = false;
      mqttDisconnectCount++;
      if (everMqttConnected)
      {
        mqttDownStartMs = now;
      }
    }
    else if (everMqttConnected && mqttDownStartMs == 0)
    {
      mqttDownStartMs = now;
    }

    if (now - lastReconnectAttempt >= RECONNECT_INTERVAL_MS)
    {
      lastReconnectAttempt = now;
      reconnect(now);
    }
  }
  else
  {
    if (!wasMqttConnected)
    {
      wasMqttConnected = true;
      if (mqttDownStartMs > 0)
      {
        lastRecoveryMs = now - mqttDownStartMs;
        mqttDowntimeMs += lastRecoveryMs;
        mqttDownStartMs = 0;
      }
    }

    if (now - lastTelemetryMs >= TELEMETRY_INTERVAL_MS)
    {
      lastTelemetryMs = now;
      publishTelemetry(now);
    }

    client.loop();
  }
}
