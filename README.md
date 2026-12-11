# s3_mini_pro_Cpp — Відмовостійкий IoT-вузол на C++ (Wemos D1 mini / ESP8266)

Відмовостійкий IoT-вузол на базі **Wemos D1 mini (ESP8266)**, написаний на C++ (PlatformIO / Arduino framework), який підтримує неблокуюче перепідключення до MQTT-брокера, **Last Will and Testament (LWT)**, локальний `fallback`-режим без зв'язку, підрахунок метрик стійкості (`disconnects`, `recoveries`, `downtime_ms`, `mttr_ms`) та передає телеметрію й приймає команди через вебпанель на **Flask**[cite: 1, 2].

---

## Архітектура та середовище

* **Мікроконтролер:** Wemos D1 mini (ESP8266), IP-адреса `192.168.0.103`, прошивка `1.1.0-resin-prep`, послідовний порт `COM9` (`115200` бод)[cite: 1, 2].
* **Хост брокера та вебпанелі:** ПК у локальній мережі з IP `192.168.0.181`[cite: 1].
* **MQTT-брокер:** Eclipse Mosquitto на порту `1883`.
* **Вебпанель:** Flask-сервер (`dashboard.py`) на порту `8080` (`http://192.168.0.181:8080`).

### MQTT-топіки

| Топік | Напрям | Призначення |
| :--- | :--- | :--- |
| `d1-mini/status` | Пристрій → Брокер (retain) | Статус вузла (`online` / `offline` через LWT) |
| `d1-mini/cmd` | Панель ↔ Пристрій | Керуючі команди (`ping`, `reboot`, довільні команди) та відповідь `pong`[cite: 2] |
| `d1-mini/telemetry` | Пристрій → Брокер / Панель | Періодичний JSON-пакет стану, діагностики та метрик надійності[cite: 2] |

---

## Метрики стійкості та телеметрія

Пристрій публікує JSON у `d1-mini/telemetry` та виводить звіти `=== Resilience / MQTT Stats ===` у Serial Monitor:

* `disconnects` — кількість зафіксованих розривів MQTT-з'єднання[cite: 2].
* `recoveries` — кількість успішних відновлень з'єднання після розривів[cite: 2].
* `downtime_ms` — сумарний час простою без активного MQTT-з'єднання (у мс)[cite: 2].
* `mttr_ms` — середній час відновлення після збою (Mean Time To Recovery, у мс)[cite: 2].
* Додаткові поля телеметрії: `ip`, `rssi`, `free_heap`, `heap_frag`, `uptime_ms`, `last_cmd`, `fw`, `fail_count`, `last_recovery_ms`[cite: 2].

---

## Структура проєкту

```text
s3_mini_pro_Cpp/
├── platformio.ini       # Конфігурація середовища d1_mini та залежностей (PubSubClient)
├── src/
│   └── main.cpp         # Прошивка ESP8266 (Wi-Fi, MQTT, LWT, fallback, метрики, симуляція)
└── dashboard.py         # Вебпанель на Flask + paho-mqtt (телеметрія, картки MTTR, керування)
