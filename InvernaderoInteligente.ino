#include <DHT.h>
#include <LiquidCrystal_I2C.h>
#include <Wire.h>
#include <SoftwareSerial.h>
#include <EEPROM.h>

// ============================================================================
// CONFIGURACIÓN DE PINES DE HARDWARE
// ============================================================================
#define DHTPIN 2        // Sensor digital temperatura y humedad ambiental (DHT11)
#define DHTTYPE DHT11
#define BUTTON_PIN 3    // Pulsador físico de parada de emergencia / reactivación
#define BT_RX_PIN 4     // Conectar al pin TX del módulo HC-05
#define BT_TX_PIN 5     // Conectar al pin RX del módulo HC-05
#define RELAY_PIN 7     // Módulo relé de 1 canal (Activo en LOW)
#define BUZZER_PIN 8    // Zumbador piezoeléctrico (Alarma)
#define LED_ROJO 9      // Indicador de alerta térmica / emergencia
#define LED_AZUL 10     // Indicador de bomba de agua activa
#define SOIL_PIN A0     // Sensor de humedad de suelo (Keyestudio / capacitivo)

// ============================================================================
// SEGURIDAD Y PROTOCOLO DE COMUNICACIÓN (ISO 27400)
// ============================================================================
const String TOKEN_SESION = "INV26";
const int DIR_EEPROM_HUM = 0;
const int DIR_EEPROM_TMP = 1;
const int DIR_EEPROM_FIRMA = 2;

// ============================================================================
// ALMACENAMIENTO TEMPORAL OFFLINE (BÚFER CIRCULAR EN SRAM)
// ============================================================================
struct LecturaOffline {
  float temp;
  uint8_t humTierra;
  uint8_t humAmb;
};

const uint8_t MAX_HISTORIAL = 25;
LecturaOffline historialOffline[MAX_HISTORIAL];
uint8_t histInicio = 0;
uint8_t histCantidad = 0;

// ============================================================================
// OBJETOS Y VARIABLES DE ESTADO
// ============================================================================
SoftwareSerial bluetooth(BT_RX_PIN, BT_TX_PIN);
DHT dht(DHTPIN, DHTTYPE);
LiquidCrystal_I2C lcd(0x27, 16, 2);

bool sistemaActivo = true;
bool modoAutomatico = true;
bool bombaActiva = false;
bool ledRojoManual = false;
bool ledAzulManual = false;
bool alarmaManual = false;

int umbralHumedad = 25;
int umbralTemp = 26;
float tempActual = 0.0;
int humAmbActual = 0;

bool enlaceBtActivo = false;
unsigned long ultimaActividadBt = 0;
const unsigned long TIMEOUT_ENLACE_MS = 10000;

bool ultimoEstadoBoton = HIGH;
unsigned long ultimoDebounce = 0;
unsigned long ultimaLectura = 0;
unsigned long ultimoBip = 0;
bool estadoBip = false;

String bufferSerialBt = "";

// ============================================================================
// FUNCIONES DE INTEGRIDAD (CHECKSUM XOR) Y FRAMING
// ============================================================================
String calcularChecksum(const String &payload) {
  byte xorSum = 0;
  for (unsigned int i = 0; i < payload.length(); i++) {
    xorSum ^= (byte)payload[i];
  }
  char hexStr[3];
  sprintf(hexStr, "%02X", xorSum);
  return String(hexStr);
}

void enviarTramaBT(const String &payload) {
  String cs = calcularChecksum(payload);
  bluetooth.print('<');
  bluetooth.print(payload);
  bluetooth.print('*');
  bluetooth.print(cs);
  bluetooth.println('>');
}

bool validarTrama(String raw, String &payloadOut) {
  raw.trim();
  if (!raw.startsWith("<") || !raw.endsWith(">")) {
    return false;
  }
  String contenido = raw.substring(1, raw.length() - 1);
  int idxAsterisco = contenido.lastIndexOf('*');
  if (idxAsterisco <= 0) {
    return false;
  }
  String payload = contenido.substring(0, idxAsterisco);
  String csRecibido = contenido.substring(idxAsterisco + 1);
  csRecibido.toUpperCase();

  if (calcularChecksum(payload) != csRecibido) {
    return false;
  }
  payloadOut = payload;
  return true;
}

// ============================================================================
// GESTIÓN DE BÚFER CIRCULAR OFFLINE Y EEPROM
// ============================================================================
void guardarEnBufferOffline(float t, uint8_t ht, uint8_t ha) {
  uint8_t idx = (histInicio + histCantidad) % MAX_HISTORIAL;
  historialOffline[idx] = {t, ht, ha};
  if (histCantidad < MAX_HISTORIAL) {
    histCantidad++;
  } else {
    histInicio = (histInicio + 1) % MAX_HISTORIAL;
  }
}

void vaciarBufferHaciaApp() {
  enviarTramaBT("SYNC_START:" + String(histCantidad));
  while (histCantidad > 0) {
    LecturaOffline reg = historialOffline[histInicio];
    String tramaHist = "HIST:T:" + String(reg.temp, 1) +
                       ",HT:" + String(reg.humTierra) +
                       ",HA:" + String(reg.humAmb);
    enviarTramaBT(tramaHist);
    histInicio = (histInicio + 1) % MAX_HISTORIAL;
    histCantidad--;
    delay(35);
  }
  enviarTramaBT("SYNC_END");
}

void cargarConfiguracionEEPROM() {
  if (EEPROM.read(DIR_EEPROM_FIRMA) == 0xA5) {
    int hGuardada = EEPROM.read(DIR_EEPROM_HUM);
    int tGuardada = EEPROM.read(DIR_EEPROM_TMP);
    if (hGuardada >= 5 && hGuardada <= 95) umbralHumedad = hGuardada;
    if (tGuardada >= 15 && tGuardada <= 45) umbralTemp = tGuardada;
  } else {
    EEPROM.write(DIR_EEPROM_FIRMA, 0xA5);
    EEPROM.write(DIR_EEPROM_HUM, umbralHumedad);
    EEPROM.write(DIR_EEPROM_TMP, umbralTemp);
  }
}

// ============================================================================
// CONTROL DE ACTUADORES Y PARADA DE EMERGENCIA
// ============================================================================
void ejecutarParadaEmergencia() {
  sistemaActivo = false;
  bombaActiva = false;
  ledRojoManual = false;
  ledAzulManual = false;
  alarmaManual = false;

  digitalWrite(RELAY_PIN, HIGH);
  digitalWrite(LED_ROJO, HIGH);
  digitalWrite(LED_AZUL, LOW);
  digitalWrite(BUZZER_PIN, LOW);

  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("PARADA EMERGENC.");
  lcd.setCursor(0, 1);
  lcd.print("Sistema Detenido");
}

void aplicarSalidasFisicas() {
  if (!sistemaActivo) {
    digitalWrite(RELAY_PIN, HIGH);
    digitalWrite(LED_AZUL, LOW);
    digitalWrite(LED_ROJO, HIGH);
    return;
  }

  digitalWrite(RELAY_PIN, bombaActiva ? LOW : HIGH);
  digitalWrite(LED_AZUL, (bombaActiva || ledAzulManual) ? HIGH : LOW);
  bool alertaCalor = (tempActual >= umbralTemp);
  digitalWrite(LED_ROJO, (alertaCalor || ledRojoManual) ? HIGH : LOW);
}

// ============================================================================
// PROCESAMIENTO DE COMANDOS AUTENTICADOS
// ============================================================================
void ejecutarComando(const String &cmd) {
  Serial.print(F("CMD Ejecutado: "));
  Serial.println(cmd);

  if (cmd == "PING") {
    enviarTramaBT("PONG");
    return;
  }
  if (cmd == "SYNC") {
    vaciarBufferHaciaApp();
    return;
  }
  if (cmd == "E1") {
    ejecutarParadaEmergencia();
    enviarTramaBT("ACK:E1");
    return;
  }
  if (cmd == "E0") {
    sistemaActivo = true;
    lcd.clear();
    aplicarSalidasFisicas();
    enviarTramaBT("ACK:E0");
    return;
  }

  if (!sistemaActivo) {
    enviarTramaBT("ERR:STOPPED");
    return;
  }

  if (cmd == "M1") {
    modoAutomatico = true;
  } else if (cmd == "M0") {
    modoAutomatico = false;
  } else if (cmd == "B1") {
    modoAutomatico = false;
    bombaActiva = true;
  } else if (cmd == "B0") {
    modoAutomatico = false;
    bombaActiva = false;
  } else if (cmd == "R1") {
    ledRojoManual = true;
  } else if (cmd == "R0") {
    ledRojoManual = false;
  } else if (cmd == "A1") {
    ledAzulManual = true;
  } else if (cmd == "A0") {
    ledAzulManual = false;
  } else if (cmd == "S1") {
    alarmaManual = true;
  } else if (cmd == "S0") {
    alarmaManual = false;
  } else if (cmd.startsWith("U")) {
    int nuevoUmbral = cmd.substring(1).toInt();
    if (nuevoUmbral >= 5 && nuevoUmbral <= 95) {
      umbralHumedad = nuevoUmbral;
      EEPROM.update(DIR_EEPROM_HUM, umbralHumedad);
    }
  } else if (cmd.startsWith("K")) {
    int nuevaTemp = cmd.substring(1).toInt();
    if (nuevaTemp >= 15 && nuevaTemp <= 45) {
      umbralTemp = nuevaTemp;
      EEPROM.update(DIR_EEPROM_TMP, umbralTemp);
    }
  } else {
    enviarTramaBT("ERR:CMD");
    return;
  }

  aplicarSalidasFisicas();
  enviarTramaBT("ACK:" + cmd);
}

void procesarEntradaBluetooth() {
  while (bluetooth.available() > 0) {
    char c = (char)bluetooth.read();
    if (c == '\n' || c == '\r') {
      if (bufferSerialBt.length() > 0) {
        Serial.print(F("RX BT <- "));
        Serial.println(bufferSerialBt);

        String payload;
        if (validarTrama(bufferSerialBt, payload)) {
          if (payload.startsWith(TOKEN_SESION + ":")) {
            enlaceBtActivo = true;
            ultimaActividadBt = millis();
            String cmd = payload.substring(TOKEN_SESION.length() + 1);
            ejecutarComando(cmd);
          } else {
            Serial.println(F("ERROR: Token invalido"));
            enviarTramaBT("ERR:AUTH");
          }
        } else {
          Serial.println(F("ERROR: Trama sin formato <INV26:CMD*CS>"));
          enviarTramaBT("ERR:CRC");
        }
        bufferSerialBt = "";
      }
    } else if (bufferSerialBt.length() < 64) {
      bufferSerialBt += c;
    }
  }

  // Permite probar comandos escribiendo B1, R1, A1, S1 directo en Monitor Serie PC
  while (Serial.available() > 0) {
    String cmdPc = Serial.readStringUntil('\n');
    cmdPc.trim();
    if (cmdPc.length() > 0) {
      ejecutarComando(cmdPc);
    }
  }
}

// ============================================================================
// SETUP
// ============================================================================
void setup() {
  Serial.begin(9600);
  bluetooth.begin(9600);
  dht.begin();

  pinMode(RELAY_PIN, OUTPUT);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_ROJO, OUTPUT);
  pinMode(LED_AZUL, OUTPUT);
  pinMode(SOIL_PIN, INPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);

  digitalWrite(RELAY_PIN, HIGH);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_ROJO, LOW);
  digitalWrite(LED_AZUL, LOW);

  cargarConfiguracionEEPROM();

  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("Invernadero IoT ");
  lcd.setCursor(0, 1);
  lcd.print("ISO27400 + CRC  ");
  delay(1200);
  lcd.clear();

  Serial.println(F("Sistema listo. Escribe B1, R1, A1 o S1 aqui para probar hardware."));
}

// ============================================================================
// LOOP PRINCIPAL (NO BLOQUEANTE)
// ============================================================================
void loop() {
  procesarEntradaBluetooth();

  // Plan de contingencia por pérdida de conexión Bluetooth (10 s)
  if (enlaceBtActivo && (millis() - ultimaActividadBt > TIMEOUT_ENLACE_MS)) {
    enlaceBtActivo = false;
    if (!modoAutomatico) {
      modoAutomatico = true;
      bombaActiva = false;
      aplicarSalidasFisicas();
    }
  }

  // Pulsador físico (pin 3): parada de emergencia / reactivación
  bool lecturaBoton = digitalRead(BUTTON_PIN);
  if (ultimoEstadoBoton == HIGH && lecturaBoton == LOW && (millis() - ultimoDebounce > 250)) {
    ultimoDebounce = millis();
    if (sistemaActivo) {
      ejecutarParadaEmergencia();
      enviarTramaBT("EVENT:BTN_STOP");
    } else {
      sistemaActivo = true;
      lcd.clear();
      aplicarSalidasFisicas();
      enviarTramaBT("EVENT:BTN_START");
    }
  }
  ultimoEstadoBoton = lecturaBoton;

  // Telemetría, control automático y LCD cada 1,5 s
  if (millis() - ultimaLectura >= 1500) {
    ultimaLectura = millis();

    float tLeida = dht.readTemperature();
    float hLeida = dht.readHumidity();
    if (!isnan(tLeida) && !isnan(hLeida)) {
      tempActual = tLeida;
      humAmbActual = constrain((int)hLeida, 0, 100);
    }

    int crudoSuelo = analogRead(SOIL_PIN);
    int humTierra = constrain(map(crudoSuelo, 1023, 250, 0, 100), 0, 100);

    if (sistemaActivo && modoAutomatico) {
      bombaActiva = (humTierra <= umbralHumedad);
    }

    aplicarSalidasFisicas();

    if (!enlaceBtActivo) {
      guardarEnBufferOffline(tempActual, (uint8_t)humTierra, (uint8_t)humAmbActual);
    }

    String payload = "T:" + String(tempActual, 1) +
                     ",HT:" + String(humTierra) +
                     ",HA:" + String(humAmbActual) +
                     ",B:" + String(bombaActiva ? 1 : 0) +
                     ",A:" + String(sistemaActivo ? 1 : 0) +
                     ",M:" + String(modoAutomatico ? 1 : 0) +
                     ",BUF:" + String(histCantidad);
    enviarTramaBT(payload);

    if (sistemaActivo) {
      lcd.setCursor(0, 0);
      lcd.print("T:");
      lcd.print(tempActual, 1);
      lcd.print("C HA:");
      lcd.print(humAmbActual);
      lcd.print("%  ");

      lcd.setCursor(0, 1);
      lcd.print("HT:");
      lcd.print(humTierra);
      lcd.print("% ");
      lcd.print(modoAutomatico ? "A " : "M ");
      lcd.print(bombaActiva ? "ON " : "OFF");
    }
  }

  // Alarma sonora intermitente (buzzer pin 8)
  bool debeSonarAlarma = sistemaActivo && (alarmaManual || bombaActiva || (tempActual >= umbralTemp));
  if (debeSonarAlarma) {
    if (millis() - ultimoBip >= 400) {
      ultimoBip = millis();
      estadoBip = !estadoBip;
      digitalWrite(BUZZER_PIN, estadoBip);
    }
  } else {
    digitalWrite(BUZZER_PIN, LOW);
    estadoBip = false;
  }
}