/*
  LECTURA DE FC I SpO2 + CONNEXIÓ HÍBRIDA (Internet o Access Point local) - VERSIÓ 5
  Placa: ESP32 STEAMakers | Sensor: MAX30102

  Comportament:
  - Prova de connectar-se a una llista de xarxes WiFi conegudes (casa, hotspot mòbil...)
  - Si ho aconsegueix -> envia dades a Firebase (per fer servir la teva web personalitzada)
  - Si NO ho aconsegueix -> crea la seva pròpia xarxa (Access Point) amb una pàgina local senzilla

  Estats de la lectura:
  - "SENSE_DIT": no hi ha dit sobre el sensor -> fc=0, spo2=0
  - "LLEGINT": hi ha dit però encara no s'ha estabilitzat una lectura fiable
  - "OK": lectura estable i fiable
*/

#include <Wire.h>
#include "MAX30105.h"
#include "spo2_algorithm.h"
#include <WiFi.h>
#include <WiFiMulti.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <WebServer.h>

WiFiMulti wifiMulti;

// ============ XARXES WIFI CONEGUDES ============
// Afegeix aquí totes les xarxes que vulguis provar (casa, hotspot del mòbil...)
// L'ESP32 provarà de connectar-se a la primera que trobi disponible.
const char* XARXA_1_NOM = "NOM_WIFI_1";
const char* XARXA_1_PASS = "CONTRASENYA_WIFI_1";

const char* XARXA_2_NOM = "NOM_WIFI_2";
const char* XARXA_2_PASS = "CONTRASENYA_WIFI_2";

const unsigned long TEMPS_MAXIM_CONNEXIO = 10000;  // 10 segons provant de connectar

// ============ ACCESS POINT (mode local, de reserva) ============
const char* AP_NOM = "TdR_Biometric";
const char* AP_PASS = "CONTRASENYA_ACCESS_POINT";

bool modeOnline = false;   // true = connectat a Internet (Firebase) | false = mode local (Access Point)

WebServer server(80);   // Només s'utilitza en mode local

// ============ FIREBASE ============
const char* firebaseHost = "https://tdr-esp32-default-rtdb.europe-west1.firebasedatabase.app";
unsigned long ultimEnviament = 0;
const unsigned long INTERVAL_ENVIAMENT = 1000;

// ============ SENSOR ============
MAX30105 particleSensor;

#define MOSTRES_BUFFER 100
#define MOSTRES_NOVES 10
uint32_t irBuffer[MOSTRES_BUFFER];
uint32_t redBuffer[MOSTRES_BUFFER];
bool bufferPle = false;

int32_t spo2;
int8_t validSPO2;
int32_t heartRate;
int8_t validHeartRate;

#define HISTORIC_MIDA 5
int32_t historicHR[HISTORIC_MIDA];
int32_t historicSpO2[HISTORIC_MIDA];
byte historicIndex = 0;
byte historicComptador = 0;

int32_t ultimHR = 0;
int32_t ultimSpO2 = 0;
String estatLectura = "SENSE_DIT";   // "SENSE_DIT" | "LLEGINT" | "OK"

void setup() {
  Serial.begin(115200);
  delay(1000);

  // ----- 1) Sensor -----
  if (!particleSensor.begin(Wire, I2C_SPEED_FAST)) {
    Serial.println("ERROR: No s'ha trobat el sensor.");
    while (1) { delay(100); }
  }
  particleSensor.setup(60, 4, 2, 100, 411, 4096);
  Serial.println("Sensor llest.");

  // ----- 2) Intentem connectar a Internet -----
  wifiMulti.addAP(XARXA_1_NOM, XARXA_1_PASS);
  wifiMulti.addAP(XARXA_2_NOM, XARXA_2_PASS);

  Serial.println("Provant de connectar a una xarxa coneguda...");
  unsigned long inici = millis();
  while (wifiMulti.run() != WL_CONNECTED && millis() - inici < TEMPS_MAXIM_CONNEXIO) {
    delay(300);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    modeOnline = true;
    Serial.println("MODE ONLINE: connectat a Internet.");
    Serial.print("Xarxa: ");
    Serial.println(WiFi.SSID());
    Serial.print("IP: ");
    Serial.println(WiFi.localIP());
  } else {
    modeOnline = false;
    Serial.println("MODE LOCAL: no s'ha trobat cap xarxa coneguda.");
    Serial.println("Creant Access Point propi...");

    WiFi.mode(WIFI_AP);
    WiFi.softAP(AP_NOM, AP_PASS);
    Serial.print("Connecta't a la xarxa: ");
    Serial.println(AP_NOM);
    Serial.print("Adreça: http://");
    Serial.println(WiFi.softAPIP());

    server.on("/", handlePaginaPrincipal);
    server.on("/dades", handleDades);
    server.begin();
  }
}

void loop() {
  if (!modeOnline) {
    server.handleClient();
  }

  llegirSensor();

  if (modeOnline && (millis() - ultimEnviament > INTERVAL_ENVIAMENT)) {
    ultimEnviament = millis();
    enviarFirebase();
  }
}

// ======================================================
//  LECTURA DEL SENSOR
// ======================================================
void esperarMostra() {
  while (particleSensor.available() == false) {
    particleSensor.check();
    delay(1);
  }
}

void llegirSensor() {
  if (!bufferPle) {
    for (byte i = 0; i < MOSTRES_BUFFER; i++) {
      esperarMostra();
      redBuffer[i] = particleSensor.getRed();
      irBuffer[i] = particleSensor.getIR();
      particleSensor.nextSample();
    }
    bufferPle = true;
  } else {
    for (byte i = MOSTRES_NOVES; i < MOSTRES_BUFFER; i++) {
      redBuffer[i - MOSTRES_NOVES] = redBuffer[i];
      irBuffer[i - MOSTRES_NOVES] = irBuffer[i];
    }
    for (byte i = MOSTRES_BUFFER - MOSTRES_NOVES; i < MOSTRES_BUFFER; i++) {
      esperarMostra();
      redBuffer[i] = particleSensor.getRed();
      irBuffer[i] = particleSensor.getIR();
      particleSensor.nextSample();
    }
  }

  uint32_t irMitjana = 0;
  for (byte i = 0; i < MOSTRES_BUFFER; i++) irMitjana += irBuffer[i];
  irMitjana /= MOSTRES_BUFFER;

  // ----- Sense dit -----
  if (irMitjana < 50000) {
    hiHaDitReset();
    return;
  }

  // ----- Amb dit: suavitzem el senyal abans de calcular (redueix soroll d'alta freqüència) -----
  static uint32_t irSuau[MOSTRES_BUFFER];
  static uint32_t redSuau[MOSTRES_BUFFER];
  for (int i = 0; i < MOSTRES_BUFFER; i++) {
    int ini = max(0, i - 1);
    int fi = min(MOSTRES_BUFFER - 1, i + 1);
    uint32_t sumaIR = 0, sumaRed = 0;
    for (int j = ini; j <= fi; j++) {
      sumaIR += irBuffer[j];
      sumaRed += redBuffer[j];
    }
    irSuau[i] = sumaIR / (fi - ini + 1);
    redSuau[i] = sumaRed / (fi - ini + 1);
  }

  maxim_heart_rate_and_oxygen_saturation(irSuau, MOSTRES_BUFFER, redSuau,
                                          &spo2, &validSPO2, &heartRate, &validHeartRate);

  bool hrRaonable = validHeartRate && heartRate >= 40 && heartRate <= 180;
  bool spo2Raonable = validSPO2 && spo2 >= 70 && spo2 <= 100;

  if (!hrRaonable || !spo2Raonable) {
    // Encara no tenim una lectura fiable -> LLEGINT (si mai hem tingut cap lectura vàlida)
    if (historicComptador == 0) {
      estatLectura = "LLEGINT";
    }
    return;
  }

  historicHR[historicIndex] = heartRate;
  historicSpO2[historicIndex] = spo2;
  historicIndex = (historicIndex + 1) % HISTORIC_MIDA;
  if (historicComptador < HISTORIC_MIDA) historicComptador++;

  int32_t sumaHR = 0, sumaSpO2 = 0;
  for (byte i = 0; i < historicComptador; i++) {
    sumaHR += historicHR[i];
    sumaSpO2 += historicSpO2[i];
  }
  ultimHR = sumaHR / historicComptador;
  ultimSpO2 = sumaSpO2 / historicComptador;
  estatLectura = "OK";
}

void hiHaDitReset() {
  ultimHR = 0;
  ultimSpO2 = 0;
  estatLectura = "SENSE_DIT";
  historicComptador = 0;
  historicIndex = 0;
}

// ======================================================
//  MODE ONLINE: ENVIAMENT A FIREBASE
// ======================================================
void enviarFirebase() {
  if (WiFi.status() != WL_CONNECTED) return;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  String urlActual = String(firebaseHost) + "/actual.json";
  String jsonActual = "{\"fc\":" + String(ultimHR) + ",\"spo2\":" + String(ultimSpO2) +
                       ",\"estat\":\"" + estatLectura + "\"" +
                       ",\"xarxa\":\"" + WiFi.SSID() + "\"}";

  http.begin(client, urlActual);
  http.addHeader("Content-Type", "application/json");
  http.PUT(jsonActual);
  http.end();

  // Només guardem a l'històric si la lectura és fiable (per no omplir el gràfic de zeros)
  if (estatLectura == "OK") {
    String urlHistoric = String(firebaseHost) + "/historial.json";
    String jsonHistoric = "{\"fc\":" + String(ultimHR) + ",\"spo2\":" + String(ultimSpO2) +
                           ",\"temps\":" + String(millis()) + "}";
    http.begin(client, urlHistoric);
    http.addHeader("Content-Type", "application/json");
    http.POST(jsonHistoric);
    http.end();
  }
}

// ======================================================
//  MODE LOCAL: PÀGINA WEB DE RESERVA (Access Point)
// ======================================================
void handlePaginaPrincipal() {
  String html = R"(
<!DOCTYPE html>
<html lang="ca">
<head>
  <meta charset="UTF-8">
  <title>TdR - Monitor Biomètric (mode local)</title>
  <style>
    body { font-family: Arial, sans-serif; text-align: center; background: #f2f2f2; padding-top: 40px; }
    .caixa { display: inline-block; background: white; border-radius: 12px; padding: 20px 40px; margin: 10px;
             box-shadow: 0 2px 8px rgba(0,0,0,0.15); }
    .valor { font-size: 48px; font-weight: bold; color: #2a7de1; }
    .etiqueta { font-size: 18px; color: #666; }
    .estat { margin-top: 15px; font-size: 16px; color: #888; }
  </style>
</head>
<body>
  <h1>Monitor Biomètric (mode local, sense Internet)</h1>
  <div class="caixa">
    <div class="valor" id="fc">--</div>
    <div class="etiqueta">Freqüència cardíaca (bpm)</div>
  </div>
  <div class="caixa">
    <div class="valor" id="spo2">--</div>
    <div class="etiqueta">SpO2 (%)</div>
  </div>
  <p class="estat" id="estat">Carregant...</p>

  <script>
    async function actualitzar() {
      try {
        const r = await fetch('/dades');
        const d = await r.json();
        document.getElementById('fc').innerText = d.fc;
        document.getElementById('spo2').innerText = d.spo2;
        if (d.estat === 'SENSE_DIT') document.getElementById('estat').innerText = 'Posa el dit sobre el sensor...';
        else if (d.estat === 'LLEGINT') document.getElementById('estat').innerText = 'Llegint... espera uns segons';
        else document.getElementById('estat').innerText = 'Lectura estable';
      } catch (e) {
        document.getElementById('estat').innerText = 'Sense connexió amb el dispositiu';
      }
    }
    setInterval(actualitzar, 1500);
    actualitzar();
  </script>
</body>
</html>
)";
  server.send(200, "text/html", html);
}

void handleDades() {
  String json = "{\"fc\":" + String(ultimHR) + ",\"spo2\":" + String(ultimSpO2) +
                ",\"estat\":\"" + estatLectura + "\"}";
  server.send(200, "application/json", json);
}
