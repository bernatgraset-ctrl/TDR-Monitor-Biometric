/*
  LECTURA DE FC I SpO2 + CONNEXIÓ HÍBRIDA (Internet o Access Point local) - VERSIÓ 6
  Placa: ESP32 STEAMakers | Sensor: MAX30102

  Canvis respecte a la v5 (suavitzat):
  1) FC: ja no es fa servir l'algoritme de Maxim. Ara es detecten els batecs un a un
     (filtre + pics amb llindar adaptatiu) i la FC és la MEDIANA dels últims intervals.
  2) SpO2: continua amb l'algoritme de Maxim, però amb mediana i un offset (OFFSET_SPO2).
  3) Firebase s'envia des d'una tasca pròpia (nucli 0). Abans, cada enviament bloquejava
     el sensor 1-2 s i es perdien mostres (la FIFO només en guarda 32 = 1,3 s).
  4) Lectura del sensor sense bloqueigs (ja no hi ha esperarMostra()).

  Estats de la lectura:
  - "SENSE_DIT": no hi ha dit sobre el sensor -> fc=0, spo2=0
  - "LLEGINT": hi ha dit però encara no hi ha prou batecs / SpO2 vàlida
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
const unsigned long INTERVAL_ENVIAMENT = 1000;

// ============ DEPURACIÓ ============
#define DEBUG_SERIAL true   // imprimeix un resum cada segon pel monitor sèrie

// ============ SENSOR ============
MAX30105 particleSensor;

// setup(brillantor, sampleAverage, ledMode, sampleRate, pulseWidth, adcRange)
// 100 mostres/s amb mitjana de 4 -> 25 mostres/s reals (una mostra cada 40 ms)
#define MS_PER_MOSTRA 40
#define LLINDAR_DIT 50000          // IR per sota d'això = no hi ha dit

// ============ CALIBRATGE ============
// SpO2: biaix mitjà detectat a l'estudi comparatiu (prototip ~ +1 punt respecte al Beurer).
// Cal recalcular-lo amb les noves proves. NO s'aplica cap correcció a la FC.
const int OFFSET_SPO2 = -1;

// ============ PARÀMETRES DE DETECCIÓ DE BATECS ============
#define INTERVAL_MIN_MS 330        // 330 ms = 180 bpm (més ràpid = soroll)
#define INTERVAL_MAX_MS 1500       // 1500 ms = 40 bpm
#define TEMPS_SENSE_BATEC_MS 3000  // si passen 3 s sense batecs, reiniciem el ritme
#define MIN_AMPLITUD 30.0f         // amplitud mínima del senyal AC (unitats ADC); ajustable
#define MIDA_INTERVALS 8           // quants intervals fem servir per a la mediana
#define MIN_INTERVALS 4            // intervals necessaris abans de donar una FC
#define NO_PIC 0xFFFFFFFF

// Estat de la lectura (enter perquè sigui segur compartir-lo entre nuclis)
#define ESTAT_SENSE_DIT 0
#define ESTAT_LLEGINT 1
#define ESTAT_OK 2

volatile int32_t ultimHR = 0;
volatile int32_t ultimSpO2 = 0;
volatile byte estatLectura = ESTAT_SENSE_DIT;

const char* nomEstat(byte e) {
  if (e == ESTAT_OK) return "OK";
  if (e == ESTAT_LLEGINT) return "LLEGINT";
  return "SENSE_DIT";
}

// ----- Filtre i detecció de pics -----
float dcIR = 0;
bool dcInicialitzat = false;
float filtre = 0, fAnt1 = 0, fAnt2 = 0;
float envolupant = 0;
uint32_t indexMostra = 0;
uint32_t mostresDesDeDit = 0;
uint32_t ultimPicIdx = NO_PIC;
uint32_t intervalsMs[MIDA_INTERVALS];
byte nIntervals = 0;
byte indexInterval = 0;
byte rebutjatsSeguits = 0;
byte comptadorSenseDit = 0;

// ----- Buffers per a la SpO2 (algoritme de Maxim) -----
#define MOSTRES_BUFFER 100
#define MOSTRES_SPO2_CADA 25        // recalculem la SpO2 cada 25 mostres (1 s)
uint32_t irBuffer[MOSTRES_BUFFER];
uint32_t redBuffer[MOSTRES_BUFFER];
uint32_t irSuau[MOSTRES_BUFFER];
uint32_t redSuau[MOSTRES_BUFFER];
int mostresBuffer = 0;
int nousDesDeCalcul = 0;

int32_t spo2;
int8_t validSPO2;
int32_t heartRate;       // calculada per Maxim però NO es fa servir
int8_t validHeartRate;

#define HISTORIC_MIDA 5
uint32_t historicSpO2[HISTORIC_MIDA];
byte historicIndex = 0;
byte historicComptador = 0;

// ======================================================
//  SETUP
// ======================================================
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

    // Enviament a Firebase al nucli 0; la lectura del sensor es queda al nucli 1 (loop)
    xTaskCreatePinnedToCore(tascaFirebase, "firebase", 16384, NULL, 1, NULL, 0);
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

#if DEBUG_SERIAL
  static unsigned long ultimaDepuracio = 0;
  if (millis() - ultimaDepuracio >= 1000) {
    ultimaDepuracio = millis();
    Serial.printf("estat=%s FC=%d SpO2=%d intervals=%d amp=%.0f\n",
                  nomEstat(estatLectura), (int)ultimHR, (int)ultimSpO2, nIntervals, envolupant);
  }
#endif

  delay(2);
}

// ======================================================
//  LECTURA DEL SENSOR (sense bloquejos)
// ======================================================
void llegirSensor() {
  particleSensor.check();   // llegeix la FIFO del sensor
  while (particleSensor.available()) {
    uint32_t red = particleSensor.getFIFORed();
    uint32_t ir = particleSensor.getFIFOIR();
    particleSensor.nextSample();
    processarMostra(red, ir);
  }
}

void processarMostra(uint32_t red, uint32_t ir) {
  // ----- Sense dit (10 mostres seguides = 0,4 s) -----
  if (ir < LLINDAR_DIT) {
    if (comptadorSenseDit < 10) comptadorSenseDit++;
    if (comptadorSenseDit >= 10) reiniciarTot();
    return;
  }
  comptadorSenseDit = 0;

  indexMostra++;
  mostresDesDeDit++;

  // ----- Filtre: treiem la component contínua (DC) i suavitzem -----
  if (!dcInicialitzat) {
    dcIR = (float)ir;
    dcInicialitzat = true;
    filtre = 0; fAnt1 = 0; fAnt2 = 0; envolupant = 0;
  }
  dcIR += 0.03f * ((float)ir - dcIR);
  float ac = dcIR - (float)ir;          // invertit: el pic coincideix amb el màxim de sang (com fa Maxim)
  filtre += 0.35f * (ac - filtre);      // passa-baixos (~2,6 Hz)

  // ----- Si fa massa que no hi ha batecs, reiniciem el ritme -----
  if (ultimPicIdx != NO_PIC && (indexMostra - ultimPicIdx) * MS_PER_MOSTRA > TEMPS_SENSE_BATEC_MS) {
    nIntervals = 0;
    indexInterval = 0;
    ultimPicIdx = NO_PIC;
    rebutjatsSeguits = 0;
  }

  detectarBatec(filtre);
  afegirABuffers(red, ir);

  // ----- Estat -----
  if (nIntervals >= MIN_INTERVALS && historicComptador > 0) {
    estatLectura = ESTAT_OK;
  } else {
    estatLectura = ESTAT_LLEGINT;
  }
}

// ======================================================
//  DETECCIÓ DE BATECS -> FC
// ======================================================
uint32_t mediana(uint32_t* valors, byte n) {
  uint32_t t[MIDA_INTERVALS];
  for (byte i = 0; i < n; i++) t[i] = valors[i];
  for (byte i = 1; i < n; i++) {            // ordenació per inserció (n petit)
    uint32_t v = t[i];
    int j = i - 1;
    while (j >= 0 && t[j] > v) { t[j + 1] = t[j]; j--; }
    t[j + 1] = v;
  }
  if (n % 2) return t[n / 2];
  return (t[n / 2 - 1] + t[n / 2]) / 2;
}

void detectarBatec(float f) {
  // Envolupant: puja a l'instant i baixa lentament (~4 s)
  if (f > envolupant) envolupant = f; else envolupant *= 0.99f;
  float llindar = 0.4f * envolupant;

  // Pic = la mostra anterior és un màxim local, supera el llindar i hi ha prou amplitud
  bool pic = (fAnt1 > fAnt2) && (fAnt1 >= f) && (fAnt1 > llindar) && (envolupant > MIN_AMPLITUD);

  if (pic && mostresDesDeDit > 30) {        // ignorem el primer segon (filtre assentant-se)
    uint32_t idxPic = indexMostra - 1;

    if (ultimPicIdx == NO_PIC) {
      ultimPicIdx = idxPic;
    } else {
      uint32_t interval = (idxPic - ultimPicIdx) * MS_PER_MOSTRA;

      if (interval < INTERVAL_MIN_MS) {
        // Massa a prop del batec anterior: és soroll, l'ignorem
      } else if (interval > INTERVAL_MAX_MS) {
        // S'ha perdut algun batec: tornem a començar a comptar des d'aquest
        ultimPicIdx = idxPic;
      } else {
        bool acceptat = true;
        if (nIntervals >= 3) {
          uint32_t med = mediana(intervalsMs, nIntervals);
          float desviacio = ((float)interval - (float)med) / (float)med;
          if (desviacio > 0.30f) {
            // Interval molt més llarg que el normal: batec saltat, no el comptem però ens hi resituem
            acceptat = false;
            ultimPicIdx = idxPic;
            rebutjatsSeguits++;
          } else if (desviacio < -0.30f) {
            // Molt més curt que el normal: pic fals, l'ignorem
            acceptat = false;
            rebutjatsSeguits++;
          }
          if (rebutjatsSeguits >= 4) {
            // El ritme ha canviat de debò (p. ex. esforç): comencem de nou
            nIntervals = 0;
            indexInterval = 0;
            rebutjatsSeguits = 0;
            ultimPicIdx = idxPic;
            acceptat = false;
          }
        }
        if (acceptat) {
          intervalsMs[indexInterval] = interval;
          indexInterval = (indexInterval + 1) % MIDA_INTERVALS;
          if (nIntervals < MIDA_INTERVALS) nIntervals++;
          ultimPicIdx = idxPic;
          rebutjatsSeguits = 0;

          if (nIntervals >= MIN_INTERVALS) {
            uint32_t med = mediana(intervalsMs, nIntervals);
            ultimHR = (int32_t)(60000UL / med);
          }
        }
      }
    }
  }

  fAnt2 = fAnt1;
  fAnt1 = f;
}

// ======================================================
//  SpO2 (algoritme de Maxim sobre finestra de 4 s, cada 1 s)
// ======================================================
void afegirABuffers(uint32_t red, uint32_t ir) {
  if (mostresBuffer < MOSTRES_BUFFER) {
    redBuffer[mostresBuffer] = red;
    irBuffer[mostresBuffer] = ir;
    mostresBuffer++;
  } else {
    memmove(redBuffer, redBuffer + 1, (MOSTRES_BUFFER - 1) * sizeof(uint32_t));
    memmove(irBuffer, irBuffer + 1, (MOSTRES_BUFFER - 1) * sizeof(uint32_t));
    redBuffer[MOSTRES_BUFFER - 1] = red;
    irBuffer[MOSTRES_BUFFER - 1] = ir;
  }
  nousDesDeCalcul++;

  if (mostresBuffer == MOSTRES_BUFFER && nousDesDeCalcul >= MOSTRES_SPO2_CADA) {
    nousDesDeCalcul = 0;
    calcularSpO2();
  }
}

void calcularSpO2() {
  // Suavitzat de 3 punts abans de l'algoritme (com a la v5)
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

  if (validSPO2 && spo2 >= 70 && spo2 <= 100) {
    historicSpO2[historicIndex] = (uint32_t)spo2;
    historicIndex = (historicIndex + 1) % HISTORIC_MIDA;
    if (historicComptador < HISTORIC_MIDA) historicComptador++;

    int32_t m = (int32_t)mediana(historicSpO2, historicComptador);
    ultimSpO2 = constrain(m + OFFSET_SPO2, 70, 100);
  }
}

void reiniciarTot() {
  ultimHR = 0;
  ultimSpO2 = 0;
  estatLectura = ESTAT_SENSE_DIT;

  dcInicialitzat = false;
  envolupant = 0;
  mostresDesDeDit = 0;
  ultimPicIdx = NO_PIC;
  nIntervals = 0;
  indexInterval = 0;
  rebutjatsSeguits = 0;

  mostresBuffer = 0;
  nousDesDeCalcul = 0;
  historicComptador = 0;
  historicIndex = 0;
}

// ======================================================
//  MODE ONLINE: ENVIAMENT A FIREBASE (tasca independent)
// ======================================================
void tascaFirebase(void* param) {
  for (;;) {
    enviarFirebase();
    vTaskDelay(pdMS_TO_TICKS(INTERVAL_ENVIAMENT));
  }
}

void enviarFirebase() {
  if (WiFi.status() != WL_CONNECTED) return;

  // Copiem els valors una sola vegada perquè siguin coherents entre ells
  int32_t fc = ultimHR;
  int32_t sp = ultimSpO2;
  byte estat = estatLectura;

  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;

  String urlActual = String(firebaseHost) + "/actual.json";
  String jsonActual = "{\"fc\":" + String(fc) + ",\"spo2\":" + String(sp) +
                       ",\"estat\":\"" + nomEstat(estat) + "\"" +
                       ",\"xarxa\":\"" + WiFi.SSID() + "\"}";

  http.begin(client, urlActual);
  http.addHeader("Content-Type", "application/json");
  http.PUT(jsonActual);
  http.end();

  // Només guardem a l'històric si la lectura és fiable (per no omplir el gràfic de zeros)
  if (estat == ESTAT_OK) {
    String urlHistoric = String(firebaseHost) + "/historial.json";
    String jsonHistoric = "{\"fc\":" + String(fc) + ",\"spo2\":" + String(sp) +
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
  String json = "{\"fc\":" + String((int)ultimHR) + ",\"spo2\":" + String((int)ultimSpO2) +
                ",\"estat\":\"" + nomEstat(estatLectura) + "\"}";
  server.send(200, "application/json", json);
}
