/*
 * ============================================================================
 *  TRACKER GPS VOITURE  -  ESP32-WROOM + u-blox NEO-6M + SIM7600  ->  Traccar
 * ============================================================================
 *
 *  Ce que fait ce programme :
 *    - lit la position sur le GPS NEO-6M ; LED intégrée allumée = fix GPS ;
 *    - envoie la position au serveur Traccar (protocole OsmAnd, HTTP/HTTPS) :
 *        . tous les DISTANCE_INTERVAL_M mètres quand le véhicule roule,
 *        . toutes les STOP_INTERVAL_MIN minutes quand il est à l'arrêt,
 *        . immédiatement quand le contact est mis ou coupé ;
 *    - utilise le WiFi en priorité, sinon les données mobiles du SIM7600 ;
 *    - envoie l'état du contact (+ après contact sur GPIO23) : attribut
 *      "ignition" dans Traccar ;
 *    - garde les positions en mémoire s'il n'y a plus de réseau et les envoie
 *      (avec leur heure d'origine) quand la connexion revient ;
 *    - console de commandes par SMS, Bluetooth et port série USB :
 *        send      envoie la position au serveur tout de suite
 *        position  renvoie les coordonnées (réponse par SMS / dans la console)
 *        status    état du tracker (fix, WiFi, carte SIM, file d'attente...)
 *        pause     arrête l'envoi des positions (mémorisé même après coupure)
 *        resume    reprend l'envoi des positions
 *        simreset  réinitialise le SIM7600 seul
 *        reboot    redémarre l'ESP32 (et le SIM7600)
 *        debug on / debug off   active / désactive le mode debug
 *        help      liste des commandes
 *
 *  Journal affiché dans la console (USB, et Bluetooth si BT_SHOW_LOG) :
 *    [SYS] système (démarrage, contact, pause)     [GPS] récepteur GPS
 *    [NET] réseau (WiFi, SIM7600, serveur)         [SMS] SMS reçus / envoyés
 *    [CMD] commande reçue, avec sa provenance      [DBG] détails (mode debug)
 *
 *  Bibliothèques à installer (Arduino IDE > Gestionnaire de bibliothèques) :
 *    - "TinyGPSPlus" de Mikal Hart
 *    - "NimBLE-Arduino" de h2zero (version 2.x)
 *    - "TinyGSM" de Volodymyr Shymanskyy (version 0.12.0 ou plus récente)
 *
 *  Réglages Arduino IDE (menu Outils) :
 *    - Type de carte    : "ESP32 Dev Module"
 *    - Partition Scheme : "Huge APP (3MB No OTA/1MB SPIFFS)"
 *      (le programme est trop gros pour la partition par défaut : sans ce
 *      réglage, erreur "Sketch too big" à la compilation)
 *
 *  Console Bluetooth : c'est du Bluetooth basse consommation (BLE), qui prend
 *  beaucoup moins de mémoire que le Bluetooth classique. Sur le téléphone,
 *  utiliser une appli de terminal BLE, par exemple "Serial Bluetooth Terminal"
 *  (Android), et saisir le code BT_PASSKEY à la première connexion.
 *
 *  Câblage :
 *    NEO-6M   TX -> GPIO16 (RX ESP32)      RX -> GPIO17 (TX ESP32)
 *    SIM7600  TX -> GPIO4  (RX ESP32)      RX -> GPIO5  (TX ESP32)
 *    + après contact -> GPIO23, OBLIGATOIREMENT à travers un pont diviseur
 *      (ex. 10 kOhm / 3,3 kOhm + diode Zener 3,3 V) ou un optocoupleur :
 *      l'ESP32 ne supporte que 3,3 V, du 12 V direct le détruit.
 *    Le SIM7600 doit avoir sa propre alimentation (pointes de courant de 2 A),
 *    masses communes avec l'ESP32.
 *
 *  Côté Traccar : créer un appareil dont l'identifiant est DEVICE_ID.
 * ============================================================================
 */

#include <Arduino.h>   // doit rester avant la configuration (types uint16_t, uint32_t...)

// ============================================================================
//  CONFIGURATION  -  tout ce qu'il y a à adapter est ici
// ============================================================================

// --- WiFi (utilisé en priorité) ---------------------------------------------
// Connexion essayée au démarrage ; en cas d'échec, le WiFi est éteint puis
// réessayé toutes les WIFI_RETRY_MIN minutes.
const char* WIFI_SSID     = "NOM_DU_WIFI";       // "" = ne pas utiliser le WiFi
const char* WIFI_PASSWORD = "MOT_DE_PASSE_WIFI";
const uint32_t WIFI_RETRY_MIN = 15;              // minutes entre deux tentatives quand le WiFi est absent

// --- Données mobiles (SIM7600), utilisées s'il n'y a pas de WiFi ------------
const char* APN      = "VOTRE_APN";  // APN de l'opérateur (ex. "free" chez Free Mobile, "orange" chez Orange)
const char* APN_USER = "";           // souvent vide
const char* APN_PASS = "";           // souvent vide
const char* SIM_PIN  = "";           // code PIN de la carte SIM, "" si le PIN est désactivé

// --- Serveur Traccar --------------------------------------------------------
const char*    TRACCAR_HOST = "traccar.exemple.com";  // adresse du serveur, sans "http://" ni "https://"
const bool     TRACCAR_HTTPS = true;                  // false = HTTP (non chiffré), true = HTTPS (chiffré)
const uint16_t TRACCAR_PORT = 443;                    // port du serveur, à accorder avec TRACCAR_HTTPS :
                                                      //   HTTP  : 5055 (Traccar en direct) ou 80 (reverse proxy)
                                                      //   HTTPS : 443 en général (reverse proxy)
const char*    DEVICE_ID    = "voiture-esp32";        // identifiant de l'appareil créé dans Traccar
                                                      // (lettres/chiffres/tirets, sans espace)

// --- Fréquence d'envoi ------------------------------------------------------
const uint32_t DISTANCE_INTERVAL_M = 100;   // en mouvement : une position tous les X mètres
const uint32_t STOP_INTERVAL_MIN   = 5;     // à l'arrêt    : une position toutes les X minutes
const float    MOVING_SPEED_KMH    = 5.0;   // vitesse à partir de laquelle on considère que ça roule
                                            // (évite les faux déplacements dus à la dérive du GPS)
const uint32_t MIN_SEND_INTERVAL_S = 5;     // délai minimum entre deux envois "distance"
                                            // (à 130 km/h, 100 m = 3 s) ; 0 = pas de limite

// --- Console (SMS / Bluetooth / port série USB) -----------------------------
const char* BT_NAME            = "Tracker-GPS";  // nom Bluetooth visible depuis le téléphone,
                                                 // "" = Bluetooth désactivé
const uint32_t BT_PASSKEY      = 123456;         // code Bluetooth demandé par le téléphone, À CHANGER :
                                                 // 6 chiffres, sans commencer par 0
const char* SMS_ALLOWED_NUMBER = "";             // ex. "+33612345678" : seul ce numéro peut envoyer
                                                 // des commandes. "" = tous les numéros acceptés.
const bool  DEBUG_MODE         = false;          // mode debug au démarrage : lignes [DBG] en plus dans
                                                 // la console. Se change aussi avec les commandes
                                                 // "debug on" et "debug off" (jusqu'au redémarrage).
const bool  BT_SHOW_LOG        = true;           // true  = le journal ([SYS], [NET]...) s'affiche aussi
                                                 //         dans la console Bluetooth
                                                 // false = le Bluetooth ne reçoit que les réponses
                                                 //         aux commandes

// --- Broches ----------------------------------------------------------------
const int  GPS_UART_TX_PIN      = 17;    // TX de l'ESP32 -> RX du GPS
const int  GPS_UART_RX_PIN      = 16;    // RX de l'ESP32 <- TX du GPS
const int  SIM_UART_TX_PIN      = 5;     // TX de l'ESP32 -> RX du SIM7600
const int  SIM_UART_RX_PIN      = 4;     // RX de l'ESP32 <- TX du SIM7600
const int  IGNITION_PIN         = 23;    // + après contact (ramené à 3,3 V !)
const bool IGNITION_ACTIVE_HIGH = true;  // true : niveau haut = contact mis (false avec un optocoupleur vers la masse)
const int  LED_PIN              = 2;     // LED intégrée (GPIO2 sur la plupart des cartes ESP32)

// Broche RESET du SIM7600 (facultatif) : permet de réinitialiser le module même
// s'il est complètement bloqué. -1 = non branchée.
const int  SIM_RESET_PIN        = -1;
const int  SIM_RESET_ACTIVE     = LOW;   // LOW : relié directement à RESET ; HIGH : à travers un transistor

// --- Vitesses des ports série -----------------------------------------------
const uint32_t GPS_BAUD = 9600;     // valeur d'usine du NEO-6M
const uint32_t SIM_BAUD = 115200;   // valeur d'usine du SIM7600

// --- SIM7600 : fréquence des nouvelles tentatives ---------------------------
const uint32_t MODEM_RETRY_S   = 60;  // le SIM7600 ne répond pas : nouvel essai toutes les X secondes
                                      // (toutes les 5 s pendant la 1re minute, le temps qu'il démarre)
const uint32_t SIM_RECHECK_MIN = 10;  // pas de carte SIM : nouvelle vérification toutes les X minutes
                                      // (0 = plus aucune vérification jusqu'au prochain redémarrage).
                                      // Après avoir inséré une carte, le plus sûr est la commande reboot.

// --- Réglages avancés (normalement rien à changer) --------------------------
const uint32_t GPS_FIX_TIMEOUT_MS   = 3000;   // sans position valide depuis ce délai = fix perdu
const uint32_t IGNITION_DEBOUNCE_MS = 500;    // anti-rebond du signal de contact
const uint16_t OUTBOX_SIZE          = 50;     // nombre de positions gardées en mémoire sans réseau
const uint32_t SEND_RETRY_MS        = 10000;  // attente avant un nouvel essai après un échec d'envoi
const uint32_t HTTP_TIMEOUT_MS      = 10000;  // attente maximum de la réponse du serveur
const uint32_t WIFI_CONNECT_MS      = 20000;  // durée maximum d'une tentative de connexion WiFi
const uint32_t SMS_POLL_INTERVAL_MS = 5000;   // intervalle de lecture des SMS reçus

// Pour aller plus loin que le mode debug : décommenter pour voir toutes les
// commandes AT échangées avec le SIM7600 sur le port série USB.
// #define TINY_GSM_DEBUG Serial

// ============================================================================
//  FIN DE LA CONFIGURATION
// ============================================================================

#define TINY_GSM_MODEM_SIM7600
#define TINY_GSM_RX_BUFFER 1024
#define TINY_GSM_YIELD_MS 2

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <TinyGPSPlus.h>
#include <TinyGsmClient.h>
#include <esp_system.h>
#include <stdarg.h>
#include <atomic>

// Ligne de journal supplémentaire, affichée seulement en mode debug.
#define DLOG(fmt, ...) do { if (g_debug) logLine("DBG", fmt, ##__VA_ARGS__); } while (0)

// ----------------------------------------------------------------------------
//  Types
// ----------------------------------------------------------------------------

// Un relevé à envoyer au serveur.
struct Position {
  uint32_t epoch;     // heure UTC en secondes Unix (0 = heure inconnue)
  bool     hasFix;    // true = les coordonnées ci-dessous sont valides
  bool     ignition;  // état du contact
  uint8_t  sats;      // nombre de satellites
  double   lat;
  double   lon;
  float    speedKn;   // vitesse en noeuds (unité attendue par Traccar)
  float    course;    // cap en degrés
  float    altitude;  // mètres
  float    hdop;
};

enum class SendResult { Sent, Retry, Drop };
enum class Command    { Unknown, Send, Position, Status, Help, Reboot, Pause, Resume, SimReset, DebugOn, DebugOff, DebugShow };

// Où en est le SIM7600.
enum class ModemState {
  Offline,   // ne répond pas (pas encore démarré, pas branché...)
  CheckSim,  // répond : recherche de la carte SIM en cours
  NoSim,     // répond, mais pas de carte SIM utilisable : ni SMS ni données mobiles
  Ready      // carte SIM présente : SMS et données mobiles utilisables
};
enum class SimState { Unknown, Absent, Locked, Ready };

// État du réseau, tenu à jour par la tâche réseau pour la commande "status".
struct NetStatus {
  bool     wifiUp;
  char     ip[16];
  bool     modemUp;       // le SIM7600 répond aux commandes AT
  SimState sim;
  bool     registered;    // enregistré sur le réseau mobile
  int16_t  signal;        // qualité du signal, 0 à 31 (99 = inconnue)
  bool     everSent;      // au moins une tentative d'envoi au serveur
  uint32_t lastSendMs;    // millis() de la dernière tentative
  int16_t  lastHttp;      // code HTTP reçu (0 = pas de réponse)
  char     lastVia[8];    // "WiFi", "4G" ou "" (aucun réseau)
  char     lastUrl[240];  // dernier lien envoyé au serveur
};

// Lecture d'une ligne de commande sur un flux (Bluetooth ou USB).
// La ligne est validée par un retour chariot, ou après 1 s sans nouveau
// caractère (pour les terminaux réglés sur "pas de fin de ligne").
struct LineReader {
  String   buffer;
  uint32_t lastCharMs = 0;

  bool poll(Stream& io, String& line) {
    while (io.available() > 0) {
      const char c = (char)io.read();
      lastCharMs = millis();
      if (c == '\r' || c == '\n') {
        if (buffer.length() > 0) { line = buffer; buffer = ""; return true; }
      } else if (buffer.length() < 64) {
        buffer += c;
      }
    }
    if (buffer.length() > 0 && millis() - lastCharMs > 1000) {
      line = buffer; buffer = ""; return true;
    }
    return false;
  }
};

// Console série par Bluetooth basse consommation (BLE), au format "Nordic UART"
// reconnu par la plupart des applis de terminal Bluetooth.
// Sécurité : liaison chiffrée et code à 6 chiffres obligatoires. Rien n'est
// envoyé au téléphone, ni accepté de lui, tant que le code n'est pas validé.
// Les rappels de NimBLE (onXxx) arrivent dans une autre tâche : ils ne font que
// noter ce qui se passe, et poll(), appelée par loop(), agit en conséquence.
class BleConsole : public Stream, public NimBLEServerCallbacks, public NimBLECharacteristicCallbacks {
 public:
  enum class Event { None, Ready, Gone, Refused, Locked };

  // forgetPhones = true : oublie les téléphones déjà appairés (le code a changé).
  bool begin(const char* name, uint32_t passkey, bool forgetPhones) {
    _passkey = passkey;
    _rx      = xQueueCreate(256, 1);
    if (_rx == nullptr || !NimBLEDevice::init(name)) return false;
    if (forgetPhones) NimBLEDevice::deleteAllBonds();
    NimBLEDevice::setMTU(247);
    NimBLEDevice::setSecurityAuth(true, true, true);          // appairage mémorisé, code obligatoire, chiffré
    NimBLEDevice::setSecurityPasskey(passkey);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);   // c'est le téléphone qui saisit le code
    _server = NimBLEDevice::createServer();
    _server->setCallbacks(this, false);
    NimBLEService* service = _server->createService("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
    _tx = service->createCharacteristic("6E400003-B5A3-F393-E0A9-E50E24DCCA9E", NIMBLE_PROPERTY::NOTIFY);
    NimBLECharacteristic* rx = service->createCharacteristic(
        "6E400002-B5A3-F393-E0A9-E50E24DCCA9E",
        NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC | NIMBLE_PROPERTY::WRITE_AUTHEN);
    _tx->setCallbacks(this);
    rx->setCallbacks(this);
    service->start();
    _server->start();
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->addServiceUUID("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
    adv->enableScanResponse(true);                            // l'UUID et le nom ne tiennent pas ensemble
    adv->setName(name);
    _started = true;
    return true;
  }

  // À appeler régulièrement depuis loop().
  Event poll() {
    if (!_started) return Event::None;
    if (_conn != NO_CONN && !_secure && millis() - _connMs > 60000) {
      NimBLEDevice::getServer()->disconnect(_conn);           // code jamais saisi : on libère la place
      _connMs = millis();
    }
    if (_locked && millis() - _lockMs > LOCK_MS) { _locked = false; _failures = 0; }
    if (_gone.exchange(false)) {
      if (_goneSecure) return Event::Gone;
      if (++_failures >= MAX_FAILURES) { _locked = true; _lockMs = millis(); return Event::Locked; }
      return Event::Refused;
    }
    if (_conn == NO_CONN && !_locked && !NimBLEDevice::getAdvertising()->isAdvertising() &&
        millis() - _advTryMs > 500) {
      _advTryMs = millis();
      NimBLEDevice::getAdvertising()->start();
    }
    if (_secure && _subscribed && !_announced) { _announced = true; _failures = 0; return Event::Ready; }
    return Event::None;
  }

  bool started() const   { return _started; }
  bool locked() const    { return _locked; }
  bool hasClient() const { return _secure && _subscribed && _conn != NO_CONN; }

  int    available() override { return _rx != nullptr ? (int)uxQueueMessagesWaiting(_rx) : 0; }
  int    read() override      { uint8_t c; return (_rx != nullptr && xQueueReceive(_rx, &c, 0) == pdTRUE) ? c : -1; }
  int    peek() override      { return -1; }
  void   flush() override     {}
  size_t write(uint8_t c) override { return write(&c, 1); }
  // Un seul paquet à la fois ; renvoie le nombre d'octets acceptés (0 = réessayer plus tard).
  size_t write(const uint8_t* data, size_t size) override {
    if (!hasClient()) return 0;
    const uint16_t mtu = _mtu;
    const size_t   max = mtu > 23 ? mtu - 3u : 20u;
    const size_t   n   = size < max ? size : max;
    return _tx->notify(data, n, _conn) ? n : 0;
  }

  // --- rappels NimBLE ---
  void onConnect(NimBLEServer*, NimBLEConnInfo& info) override {
    _secure = false; _subscribed = false; _announced = false;
    _mtu = 23; _connMs = millis(); _conn = info.getConnHandle();
    NimBLEDevice::startSecurity(info.getConnHandle());        // demande le code tout de suite
  }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override {
    _goneSecure = _secure.load();
    _secure = false; _subscribed = false; _conn = NO_CONN;
    _gone = true;
  }
  void onAuthenticationComplete(NimBLEConnInfo& info) override {
    if (info.isEncrypted() && info.isAuthenticated()) { _mtu = info.getMTU(); _secure = true; }
    else NimBLEDevice::getServer()->disconnect(info.getConnHandle());
  }
  void onMTUChange(uint16_t mtu, NimBLEConnInfo&) override { _mtu = mtu; }
  uint32_t onPassKeyDisplay() override { return _passkey; }
  void onSubscribe(NimBLECharacteristic*, NimBLEConnInfo&, uint16_t value) override { _subscribed = (value != 0); }
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo& info) override {
    if (!info.isEncrypted() || !info.isAuthenticated()) return;
    const NimBLEAttValue v = c->getValue();
    for (size_t i = 0; i < v.size(); i++) xQueueSend(_rx, v.data() + i, 0);
  }

 private:
  static constexpr uint16_t NO_CONN      = 0xFFFF;
  static constexpr uint8_t  MAX_FAILURES = 5;                 // connexions sans le bon code avant blocage
  static constexpr uint32_t LOCK_MS      = 15 * 60000u;       // durée du blocage
  NimBLEServer*         _server   = nullptr;
  NimBLECharacteristic* _tx       = nullptr;
  QueueHandle_t         _rx       = nullptr;
  uint32_t              _passkey  = 0;
  uint32_t              _lockMs   = 0;
  uint32_t              _advTryMs = 0;
  uint8_t               _failures = 0;
  bool                  _started  = false;
  bool                  _locked   = false;
  std::atomic<uint16_t> _conn{NO_CONN};
  std::atomic<uint16_t> _mtu{23};
  std::atomic<uint32_t> _connMs{0};
  std::atomic<bool>     _secure{false};
  std::atomic<bool>     _subscribed{false};
  std::atomic<bool>     _announced{false};
  std::atomic<bool>     _gone{false};
  std::atomic<bool>     _goneSecure{false};
};

// ----------------------------------------------------------------------------
//  Objets et variables globales
// ----------------------------------------------------------------------------

HardwareSerial  SerialGPS(2);   // UART2 -> GPS
HardwareSerial  SerialAT(1);    // UART1 -> SIM7600
BleConsole      SerialBT;
Preferences     prefs;
TinyGPSPlus     gps;
TinyGsm         modem(SerialAT);
TinyGsmClient   gsmClient(modem);

// Durées internes
static const uint32_t MODEM_BOOT_WINDOW_MS  = 60000;  // période pendant laquelle on cherche le SIM7600 souvent
static const uint32_t MODEM_FAST_RETRY_MS   = 5000;   // ...à cet intervalle
static const uint32_t SIM_DETECT_WINDOW_MS  = 10000;  // temps laissé au SIM7600 pour lire la carte SIM
static const uint32_t CELL_INFO_INTERVAL_MS = 30000;  // rafraîchissement réseau mobile / signal
static const uint32_t NET_STARTUP_GRACE_MS  = 30000;  // au démarrage, délai avant de signaler "aucun réseau"
static const uint32_t SIM_RESET_BOOT_MS     = 25000;  // temps de redémarrage du SIM7600
static const uint32_t SIM_UNBLOCK_EVERY_MS  = 300000; // SIM7600 muet : déblocage au plus toutes les 5 min
static const uint32_t SIM_HARD_EVERY_MS     = 600000; // ...et broche RESET au plus toutes les 10 min
static const size_t   BT_BUFFER_SIZE        = 3072;   // tampon du journal Bluetooth (dernières lignes)

// Le programme tourne dans deux tâches :
//   - loop()        : GPS, LED, contact, décision d'envoi, console Bluetooth/USB
//   - networkTask() : WiFi, SIM7600, envoi au serveur, SMS (opérations lentes)
// Les variables ci-dessous sont partagées entre les deux.
static QueueHandle_t     g_outbox     = nullptr;  // file des positions à envoyer
static SemaphoreHandle_t g_stateMutex = nullptr;  // protège le bloc "état partagé" ci-dessous
static SemaphoreHandle_t g_logMutex   = nullptr;  // protège la console (USB + tampon Bluetooth)
static std::atomic<bool> g_paused{false};         // envoi automatique en pause
static std::atomic<bool> g_forceSend{false};      // envoi immédiat demandé (commande "send")
static std::atomic<bool> g_debug{DEBUG_MODE};     // mode debug (commandes "debug on" / "debug off")
static std::atomic<bool> g_simResetAsked{false};  // réinitialisation du SIM7600 demandée (commande "simreset")
static std::atomic<bool> g_hasPending{false};     // une position est en cours d'envoi

// État partagé (protégé par g_stateMutex)
static Position  g_live      = {};     // dernier état connu (pour "position" et "status")
static bool      g_everFix   = false;  // true dès qu'on a eu au moins un fix
static uint32_t  g_lastFixMs = 0;      // millis() du dernier fix
static uint8_t   g_satsNow   = 0;      // satellites utilisés en ce moment
static bool      g_gpsAlive  = false;  // le GPS envoie des trames lisibles
static NetStatus g_net       = {};     // état du réseau

// Tampon circulaire du journal Bluetooth (protégé par g_logMutex)
static char   g_btBuffer[BT_BUFFER_SIZE];
static size_t g_btHead = 0;
static size_t g_btLen  = 0;

// Variables de la tâche loop()
static bool       g_fix             = false;   // le GPS a un fix en ce moment
static bool       g_ignition        = false;   // état du contact (après anti-rebond)
static bool       g_ignRaw          = false;
static uint32_t   g_ignRawSinceMs   = 0;
static uint32_t   g_epochBase       = 0;       // horloge : heure GPS...
static uint32_t   g_epochBaseMs     = 0;       // ...et millis() correspondant
static bool       g_firstLoop       = true;
static uint32_t   g_lastSendMs      = 0;       // millis() de la dernière position mise en file
static bool       g_haveLastSentPos = false;
static double     g_lastSentLat     = 0;
static double     g_lastSentLon     = 0;
static uint32_t   g_gpsOkCount      = 0;       // trames GPS valides reçues
static uint32_t   g_gpsOkMs         = 0;       // millis() de la dernière trame valide
static bool       g_gpsWarned       = false;
static uint32_t   g_gpsDebugMs      = 0;
static LineReader g_usbReader;
static LineReader g_btReader;

// Variables de la tâche réseau
static ModemState g_modemState        = ModemState::Offline;
static SimState   g_simState          = SimState::Unknown;
static bool       g_modemNeedsReset   = false;
static uint8_t    g_modemSilentCount  = 0;      // essais sans réponse consécutifs
static bool       g_modemUnblockDone  = false;
static uint32_t   g_modemUnblockMs    = 0;      // dernier déblocage tenté
static uint32_t   g_modemHardMs       = 0;      // dernière réinitialisation automatique par la broche RESET
static uint32_t   g_modemNextMs       = 0;      // prochain essai / prochaine vérification
static uint32_t   g_modemFastUntilMs  = MODEM_BOOT_WINDOW_MS;
static bool       g_modemSilentLogged = false;
static uint8_t    g_modemFailCount    = 0;
static uint32_t   g_simCheckStartMs   = 0;
static bool       g_simRecheck        = false;  // vérification périodique (silencieuse si rien ne change)
static bool       g_pinTried          = false;  // le code PIN a déjà été envoyé depuis le démarrage
static uint32_t   g_cellNextMs        = 0;
static bool       g_cellWasRegistered = false;
static bool       g_wifiTrying        = false;  // tentative de connexion en cours
static uint32_t   g_wifiTryStartMs    = 0;
static uint32_t   g_wifiNextMs        = 0;      // prochaine tentative (WiFi éteint d'ici là)
static bool       g_wifiWasUp         = false;
static uint32_t   g_lastSmsPollMs     = 0;
static Position   g_pending           = {};     // position en cours d'envoi
static bool       g_retryWait         = false;
static uint32_t   g_lastFailMs        = 0;
static uint32_t   g_failStreak        = 0;      // échecs d'envoi consécutifs
static uint32_t   g_netDebugMs        = 0;
static bool       g_noMemLogged       = false;

// ----------------------------------------------------------------------------
//  Journal : console USB + console Bluetooth
// ----------------------------------------------------------------------------

static void logLine(const char* tag, const char* fmt, ...);

// Écrit un texte sur la console USB et/ou Bluetooth.
// Le Bluetooth passe par un tampon vidé dans loop() : seule la tâche loop()
// écrit donc sur le Bluetooth, et les dernières lignes sont gardées pour être
// affichées quand un téléphone se connecte.
static void consoleWrite(const char* text, bool toUsb, bool toBluetooth) {
  if (g_logMutex != nullptr) xSemaphoreTake(g_logMutex, portMAX_DELAY);
  if (toUsb) Serial.print(text);
  if (toBluetooth) {
    for (const char* c = text; *c != '\0'; c++) {
      if (g_btLen == BT_BUFFER_SIZE) {             // tampon plein : on écrase le plus ancien
        g_btHead = (g_btHead + 1) % BT_BUFFER_SIZE;
        g_btLen--;
      }
      g_btBuffer[(g_btHead + g_btLen) % BT_BUFFER_SIZE] = *c;
      g_btLen++;
    }
  }
  if (g_logMutex != nullptr) xSemaphoreGive(g_logMutex);
}

// Démarre la console Bluetooth.
static void btSetup() {
  if (BT_NAME[0] == '\0') return;
  // Si le code a été modifié, les téléphones déjà appairés doivent le ressaisir.
  const bool changed = prefs.getUInt("btpin", 0) != BT_PASSKEY;
  if (!SerialBT.begin(BT_NAME, BT_PASSKEY, changed)) {
    logLine("SYS", "Bluetooth : echec du demarrage");
    return;
  }
  if (changed) prefs.putUInt("btpin", BT_PASSKEY);
}

// Suit les connexions Bluetooth. À n'appeler que depuis loop().
static void btMaintain() {
  switch (SerialBT.poll()) {
    case BleConsole::Event::Ready:   logLine("SYS", "Bluetooth : telephone connecte (code valide)"); break;
    case BleConsole::Event::Gone:    logLine("SYS", "Bluetooth : telephone deconnecte"); break;
    case BleConsole::Event::Refused: logLine("SYS", "Bluetooth : connexion refusee (code absent ou incorrect)"); break;
    case BleConsole::Event::Locked:
      logLine("SYS", "Bluetooth : trop d'echecs, connexions bloquees pendant 15 min");
      break;
    default: break;
  }
}

// Envoie le contenu du tampon au téléphone connecté en Bluetooth (un paquet
// par appel, ou tout le tampon en 2 s maximum si everything = true).
// À n'appeler que depuis la tâche loop().
static void btFlush(bool everything) {
  const uint32_t start = millis();
  while (SerialBT.hasClient()) {
    char   chunk[200];
    size_t n = 0;
    xSemaphoreTake(g_logMutex, portMAX_DELAY);
    while (n < sizeof(chunk) && n < g_btLen) {
      chunk[n] = g_btBuffer[(g_btHead + n) % BT_BUFFER_SIZE];
      n++;
    }
    const size_t sent = n > 0 ? SerialBT.write((const uint8_t*)chunk, n) : 0;
    g_btHead = (g_btHead + sent) % BT_BUFFER_SIZE;            // on ne retire que ce qui est parti
    g_btLen -= sent;
    const bool empty = (g_btLen == 0);
    xSemaphoreGive(g_logMutex);
    if (empty || !everything || millis() - start > 2000) break;
    delay(20);
  }
}

// Affiche une ligne de journal précédée de son en-tête : [SYS], [GPS], [NET],
// [SMS], [CMD] ou [DBG].
static void logLine(const char* tag, const char* fmt, ...) {
  char   line[320];
  size_t n = 0;
  n = (size_t)snprintf(line, sizeof(line), "[%s] ", tag);
  va_list args;
  va_start(args, fmt);
  vsnprintf(line + n, sizeof(line) - n - 2, fmt, args);   // 2 caractères réservés pour la fin de ligne
  va_end(args);
  n = strlen(line);
  line[n]     = '\r';
  line[n + 1] = '\n';
  line[n + 2] = '\0';
  consoleWrite(line, true, BT_SHOW_LOG);
}

// ----------------------------------------------------------------------------
//  Outils
// ----------------------------------------------------------------------------

static void stateLock()   { xSemaphoreTake(g_stateMutex, portMAX_DELAY); }
static void stateUnlock() { xSemaphoreGive(g_stateMutex); }

// true quand l'instant t (en millis) est atteint ou dépassé.
static bool timeReached(uint32_t t) { return (int32_t)(millis() - t) >= 0; }

static bool wifiEnabled() { return WIFI_SSID[0] != '\0'; }

// Date/heure UTC -> secondes Unix.
static uint32_t toEpoch(int year, int month, int day, int hour, int minute, int second) {
  year -= (month <= 2) ? 1 : 0;
  const int      era  = year / 400;
  const unsigned yoe  = (unsigned)(year - era * 400);
  const unsigned doy  = (153u * (unsigned)(month + (month > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)day - 1u;
  const unsigned doe  = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  const uint32_t days = (uint32_t)era * 146097u + doe - 719468u;
  return days * 86400u + (uint32_t)hour * 3600u + (uint32_t)minute * 60u + (uint32_t)second;
}

// Heure courante estimée à partir de la dernière heure GPS (0 si jamais reçue).
static uint32_t nowEpoch() {
  if (g_epochBase == 0) return 0;
  return g_epochBase + (millis() - g_epochBaseMs) / 1000u;
}

// Durée lisible : "12 s", "5 min", "2 h 05 min", "3 j 4 h".
static String durationText(uint32_t ms) {
  const unsigned long s = ms / 1000u;
  if (s < 60)   return String(s) + " s";
  if (s < 3600) return String(s / 60) + " min";
  if (s < 86400) {
    const unsigned long m = (s % 3600) / 60;
    return String(s / 3600) + " h " + (m < 10 ? "0" : "") + String(m) + " min";
  }
  return String(s / 86400) + " j " + String((s % 86400) / 3600) + " h";
}

static String digitsOnly(const String& s) {
  String out;
  for (unsigned int i = 0; i < s.length(); i++) {
    if (s[i] >= '0' && s[i] <= '9') out += s[i];
  }
  return out;
}

// Compare deux numéros de téléphone sur leurs 9 derniers chiffres
// ("+33612345678" et "0612345678" sont donc identiques).
static bool sameNumber(const String& a, const String& b) {
  const String da = digitsOnly(a);
  const String db = digitsOnly(b);
  unsigned int n = 9;
  if (da.length() < n) n = da.length();
  if (db.length() < n) n = db.length();
  if (n < 8) return false;
  return da.substring(da.length() - n) == db.substring(db.length() - n);
}

// Vrai numéro de téléphone (et pas un expéditeur du type "Orange" ou un numéro court) ?
static bool looksLikePhoneNumber(const String& s) {
  if (s.length() == 0) return false;
  if (s[0] != '+' && (s[0] < '0' || s[0] > '9')) return false;
  return digitsOnly(s).length() >= 8;
}

// Code PIN déjà refusé par la carte SIM (mémorisé pour ne jamais le renvoyer).
static String refusedPin() {
  return prefs.isKey("badpin") ? prefs.getString("badpin", String()) : String();
}

static void restartEsp() {
  logLine("SYS", "Redemarrage de l'ESP32");
  Serial.flush();
  delay(500);
  ESP.restart();
}

// ----------------------------------------------------------------------------
//  Commandes de la console (appelables depuis les deux tâches)
// ----------------------------------------------------------------------------

static Command parseCommand(String text) {
  text.trim();
  text.toLowerCase();
  if (text == "send")     return Command::Send;
  if (text == "position") return Command::Position;
  if (text == "status")   return Command::Status;
  if (text == "help")     return Command::Help;
  if (text == "reboot")   return Command::Reboot;
  if (text == "pause")    return Command::Pause;
  if (text == "resume")   return Command::Resume;
  if (text == "simreset") return Command::SimReset;
  if (text == "debug on")  return Command::DebugOn;
  if (text == "debug off") return Command::DebugOff;
  if (text == "debug")     return Command::DebugShow;
  return Command::Unknown;
}

static const char* commandName(Command cmd) {
  switch (cmd) {
    case Command::Send:     return "send";
    case Command::Position: return "position";
    case Command::Status:   return "status";
    case Command::Help:     return "help";
    case Command::Reboot:   return "reboot";
    case Command::Pause:    return "pause";
    case Command::Resume:   return "resume";
    case Command::SimReset: return "simreset";
    case Command::DebugOn:   return "debug on";
    case Command::DebugOff:  return "debug off";
    case Command::DebugShow: return "debug";
    default:                return "?";
  }
}

static void setPaused(bool paused) {
  g_paused = paused;
  prefs.putBool("paused", paused);       // mémorisé : survit à un redémarrage
  if (!paused) g_forceSend = true;       // à la reprise, on envoie tout de suite une position
}

static String positionText() {
  stateLock();
  const Position p         = g_live;
  const bool     everFix   = g_everFix;
  const uint32_t lastFixMs = g_lastFixMs;
  stateUnlock();

  String s;
  String mapLink;
  if (!everFix) {
    s = "Pas encore de position GPS (aucun fix).";
  } else {
    const String coords = String(p.lat, 6) + "," + String(p.lon, 6);
    if (p.hasFix) {
      s = "Position: ";
    } else {
      s = "Derniere position (il y a " + String((unsigned long)((millis() - lastFixMs) / 1000u)) + "s): ";
    }
    s += coords;
    if (p.hasFix) {
      s += " " + String((int)(p.speedKn * 1.852f + 0.5f)) + "km/h sat:" + String((unsigned int)p.sats);
    }
    mapLink = " https://maps.google.com/?q=" + coords;
  }
  s += p.ignition ? " contact:ON" : " contact:OFF";
  if (g_paused) s += " envoi:PAUSE";
  s += mapLink;
  return s;
}

static const char* simLabel(SimState sim) {
  switch (sim) {
    case SimState::Ready:  return "OUI";
    case SimState::Absent: return "NON";
    case SimState::Locked: return "VERROUILLEE";
    default:               return "?";
  }
}

// Réponse de la commande "status". Par SMS, version courte (160 caractères maximum).
static String statusText(bool forSms) {
  stateLock();
  const Position  p         = g_live;
  const bool      everFix   = g_everFix;
  const uint32_t  lastFixMs = g_lastFixMs;
  const unsigned  sats      = g_satsNow;
  const bool      gpsAlive  = g_gpsAlive;
  const NetStatus net       = g_net;
  stateUnlock();

  const uint32_t now    = millis();
  const unsigned queued = (unsigned)uxQueueMessagesWaiting(g_outbox) + (g_hasPending ? 1u : 0u);
  const char*    wifi   = !wifiEnabled() ? "DESACTIVE" : (net.wifiUp ? "OK" : "NON");
  const char*    sim    = simLabel(net.sim);

  if (forSms) {
    String s = String("Fix:") + (p.hasFix ? "OUI" : "NON") + " Sat:" + String(sats);
    s += String("\nContact:") + (p.ignition ? "ON" : "OFF") + " Pause:" + (g_paused ? "OUI" : "NON");
    s += String("\nWiFi:") + wifi;
    if (net.wifiUp) s += String(" ") + net.ip;
    s += String("\nSIM:") + sim + " Reseau:" + (net.registered ? "OUI" : "NON");
    if (net.registered && net.signal != 99) s += " " + String((int)net.signal) + "/31";
    s += "\nFile:" + String(queued);
    s += "\nEnvoi:";
    if (!net.everSent) {
      s += "aucun";
    } else {
      s += durationText(now - net.lastSendMs);
      if (net.lastVia[0] != '\0') s += String(" ") + net.lastVia;
      if (net.lastHttp > 0) s += " " + String((int)net.lastHttp);
      else                  s += " ECHEC";
    }
    return s;
  }

  String s = String("Fix:") + (p.hasFix ? "OUI" : "NON");
  if (!gpsAlive) s += " (aucune trame recue du GPS)";
  s += "\nSat:" + String(sats);
  s += "\nPosition:";
  if (!everFix) {
    s += "inconnue";
  } else {
    s += String(p.lat, 6) + "," + String(p.lon, 6);
    if (!p.hasFix) s += " (il y a " + durationText(now - lastFixMs) + ")";
  }
  if (p.hasFix) s += "\nVitesse:" + String((int)(p.speedKn * 1.852f + 0.5f)) + " km/h";
  s += String("\nContact:") + (p.ignition ? "ON" : "OFF");
  s += String("\nWiFi:") + wifi;
  s += String("\nIP:") + (net.wifiUp ? net.ip : "");
  s += String("\nModem:") + (net.modemUp ? "OK" : "NON");
  s += String("\nSIM:") + sim;
  s += String("\nReseau mobile:") + (net.registered ? "OUI" : "NON");
  if (net.registered && net.signal != 99) s += " (signal " + String((int)net.signal) + "/31)";
  s += String("\nPause:") + (g_paused ? "OUI" : "NON");
  s += "\nFile d'attente:" + String(queued);
  s += "\nDernier envoi:";
  if (!net.everSent) {
    s += "aucun";
  } else {
    s += "il y a " + durationText(now - net.lastSendMs);
    if (net.lastHttp >= 200 && net.lastHttp < 300) {
      s += String(" via ") + net.lastVia + " (HTTP " + String((int)net.lastHttp) + ")";
    } else if (net.lastHttp > 0) {
      s += String(", REFUSE via ") + net.lastVia + " (HTTP " + String((int)net.lastHttp) + ")";
    } else if (net.lastVia[0] != '\0') {
      s += String(", ECHEC via ") + net.lastVia + " (pas de reponse du serveur)";
    } else {
      s += ", ECHEC (aucun reseau)";
    }
  }
  s += String("\nDernier lien envoye:") + net.lastUrl;
  s += String("\nBluetooth:") + (BT_NAME[0] == '\0' ? "DESACTIVE" : (!SerialBT.started() ? "NON" : SerialBT.locked() ? "BLOQUE 15 MIN"
                              : SerialBT.hasClient() ? "OK (connecte)" : "OK"));
  s += "\nMemoire libre:" + String((unsigned long)(ESP.getFreeHeap() / 1024u)) + " ko";
  s += "\nDemarre depuis:" + durationText(now);
  s += String("\nDebug:") + (g_debug ? "OUI" : "NON");
  return s;
}

static String helpText(bool forSms) {
  if (forSms) {                           // version courte : tient dans un SMS
    return "send: envoi immediat\n"
           "position: coordonnees\n"
           "status: etat du tracker\n"
           "pause: arret des envois\n"
           "resume: reprise des envois\n"
           "simreset\n"
           "reboot\n"
           "debug on/off";
  }
  return "Commandes :\n"
         "send      envoie la position immediatement\n"
         "position  affiche les coordonnees\n"
         "status    etat du tracker (fix, reseau, file...)\n"
         "pause     arrete l'envoi des positions\n"
         "resume    reprend l'envoi des positions\n"
         "simreset  reinitialise le module SIM7600\n"
         "reboot    redemarre l'ESP32\n"
         "debug on  active le mode debug (debug off pour l'arreter)\n"
         "help      cette aide";
}

// Exécute une commande et renvoie le texte de réponse (lignes séparées par \n).
//   forSms = true : réponses courtes, 160 caractères maximum
//   reboot = true en sortie : l'appelant doit redémarrer l'ESP32 après avoir répondu
static String runCommand(Command cmd, bool forSms, bool& reboot) {
  reboot = false;
  switch (cmd) {
    case Command::Send: {
      stateLock();
      const bool fix = g_live.hasFix;
      stateUnlock();
      g_forceSend = true;
      return fix ? "Envoi de la position au serveur."
                 : "Pas de fix GPS: etat envoye, le serveur garde la derniere position connue.";
    }
    case Command::Position: return positionText();
    case Command::Status:   return statusText(forSms);
    case Command::Help:     return helpText(forSms);
    case Command::Reboot:   reboot = true; return "Redemarrage du tracker...";
    case Command::Pause:    setPaused(true);  return "Envoi des positions en pause. 'resume' pour reprendre.";
    case Command::Resume:   setPaused(false); return "Envoi des positions repris.";
    case Command::SimReset: g_simResetAsked = true; return "Reinitialisation du SIM7600 (environ 30 s).";
    case Command::DebugOn:   g_debug = true;  return "Mode debug active.";
    case Command::DebugOff:  g_debug = false; return "Mode debug desactive.";
    case Command::DebugShow: return g_debug ? "Mode debug actif. 'debug off' pour l'arreter."
                                            : "Mode debug inactif. 'debug on' pour l'activer.";
    default:                return "Commande inconnue. Tapez help.";
  }
}

// ----------------------------------------------------------------------------
//  Tâche loop() : GPS, LED, contact, décision d'envoi, console Bluetooth / USB
// ----------------------------------------------------------------------------

static void feedGps() {
  while (SerialGPS.available() > 0) gps.encode((char)SerialGPS.read());
}

// Met l'horloge interne à l'heure du GPS (à chaque trame RMC complète).
static void updateClock() {
  if (!gps.date.isUpdated()) return;
  const int year = gps.date.year();   // (cette lecture efface le drapeau "updated")
  const int month = gps.date.month();
  const int day = gps.date.day();
  // Une date absente ou aberrante (GPS sans heure) est ignorée : le serveur
  // utilisera alors l'heure de réception.
  if (!gps.time.isValid() || year < 2024 || month < 1 || day < 1) return;
  g_epochBase   = toEpoch(year, month, day, gps.time.hour(), gps.time.minute(), gps.time.second());
  g_epochBaseMs = millis() - gps.time.age();
}

// Fix GPS -> LED intégrée.
static void updateFix() {
  const bool fix = gps.location.isValid() && gps.location.age() < GPS_FIX_TIMEOUT_MS;
  if (fix != g_fix) {
    g_fix = fix;
    if (fix) logLine("GPS", "Fix obtenu (%u satellites)", (unsigned int)gps.satellites.value());
    else     logLine("GPS", "Fix perdu");
  }
  digitalWrite(LED_PIN, g_fix ? HIGH : LOW);
}

// Vérifie que le GPS envoie bien des trames, et signale un problème de câblage.
static void gpsDiagnostics() {
  const uint32_t now = millis();
  const uint32_t ok  = gps.passedChecksum();
  bool alive;
  stateLock();
  alive = g_gpsAlive;
  stateUnlock();

  if (ok != g_gpsOkCount) {
    g_gpsOkCount = ok;
    g_gpsOkMs    = now;
    if (!alive) {
      alive = true;
      logLine("GPS", "Trames GPS recues%s", g_fix ? "" : ", recherche des satellites...");
    }
  } else if (alive && now - g_gpsOkMs > 5000) {
    alive = false;
    logLine("GPS", "Plus aucune trame du GPS (cablage, alimentation ?)");
  }
  stateLock();
  g_gpsAlive = alive;
  stateUnlock();

  if (!alive && !g_gpsWarned && now > 10000) {
    g_gpsWarned = true;
    if (gps.charsProcessed() == 0) {
      logLine("GPS", "Aucune donnee recue du GPS : verifier le cablage (TX du GPS -> GPIO%d) et son alimentation",
              GPS_UART_RX_PIN);
    } else {
      logLine("GPS", "Donnees du GPS illisibles : verifier GPS_BAUD (%lu)", (unsigned long)GPS_BAUD);
    }
  }
  if (g_debug && now - g_gpsDebugMs >= 10000) {
    g_gpsDebugMs = now;
    logLine("DBG", "GPS : trames OK=%lu, erreurs=%lu, fix=%s, sat=%u, hdop=%.1f, vitesse=%.1f km/h",
            (unsigned long)ok, (unsigned long)gps.failedChecksum(), g_fix ? "OUI" : "NON",
            (unsigned int)gps.satellites.value(), gps.hdop.hdop(), gps.speed.kmph());
  }
}

static bool readIgnitionRaw() {
  return digitalRead(IGNITION_PIN) == (IGNITION_ACTIVE_HIGH ? HIGH : LOW);
}

// Lit le contact avec anti-rebond. Renvoie true si l'état vient de changer.
static bool updateIgnition() {
  const bool     raw = readIgnitionRaw();
  const uint32_t now = millis();
  if (raw != g_ignRaw) {
    g_ignRaw        = raw;
    g_ignRawSinceMs = now;
  }
  if (g_ignRaw != g_ignition && now - g_ignRawSinceMs >= IGNITION_DEBOUNCE_MS) {
    g_ignition = g_ignRaw;
    logLine("SYS", "Contact : %s", g_ignition ? "ON" : "OFF");
    return true;
  }
  return false;
}

static Position capturePosition() {
  Position p = {};
  p.epoch    = nowEpoch();
  p.ignition = g_ignition;
  p.hasFix   = g_fix;
  if (g_fix) {
    p.lat      = gps.location.lat();
    p.lon      = gps.location.lng();
    p.speedKn  = gps.speed.isValid()      ? (float)gps.speed.knots()       : 0.0f;
    p.course   = gps.course.isValid()     ? (float)gps.course.deg()        : 0.0f;
    p.altitude = gps.altitude.isValid()   ? (float)gps.altitude.meters()   : 0.0f;
    p.hdop     = gps.hdop.isValid()       ? (float)gps.hdop.hdop()         : 0.0f;
    p.sats     = gps.satellites.isValid() ? (uint8_t)gps.satellites.value() : 0;
  }
  return p;
}

// Copie l'état courant dans la zone partagée (lue par "position" et "status").
static void updateLiveState() {
  const Position p = capturePosition();
  const bool satsFresh = gps.satellites.isValid() && gps.satellites.age() < GPS_FIX_TIMEOUT_MS;
  const uint8_t sats = satsFresh ? (uint8_t)gps.satellites.value() : 0;
  stateLock();
  g_satsNow = sats;
  if (p.hasFix) {
    g_live      = p;
    g_everFix   = true;
    g_lastFixMs = millis();
  } else {            // pas de fix : on garde les dernières coordonnées connues
    g_live.hasFix   = false;
    g_live.ignition = p.ignition;
    g_live.epoch    = p.epoch;
  }
  stateUnlock();
}

static void enqueuePosition(const Position& p, const char* reason) {
  if (xQueueSend(g_outbox, &p, 0) != pdTRUE) {
    Position dropped;                       // file pleine : on retire la plus ancienne
    xQueueReceive(g_outbox, &dropped, 0);
    xQueueSend(g_outbox, &p, 0);
    logLine("SYS", "File d'attente pleine : la position la plus ancienne est abandonnee");
  }
  g_lastSendMs = millis();
  if (p.hasFix) {
    g_lastSentLat     = p.lat;
    g_lastSentLon     = p.lon;
    g_haveLastSentPos = true;
    logLine("SYS", "A envoyer (%s) : %.6f,%.6f %.0f km/h contact %s", reason, p.lat, p.lon,
            (double)(p.speedKn * 1.852f), p.ignition ? "ON" : "OFF");
  } else {
    logLine("SYS", "A envoyer (%s) : etat sans position (pas de fix), contact %s", reason,
            p.ignition ? "ON" : "OFF");
  }
}

// Décide s'il faut envoyer une position maintenant.
static void checkTriggers(bool ignitionChanged) {
  const uint32_t now    = millis();
  const char*    reason = nullptr;

  if (g_forceSend.exchange(false)) {
    reason = "commande";                               // "send" ou "resume" : même en pause
  } else if (!g_paused) {
    const bool moving = g_fix && gps.speed.isValid() && gps.speed.age() < GPS_FIX_TIMEOUT_MS &&
                        gps.speed.kmph() >= MOVING_SPEED_KMH;
    if (g_firstLoop) {
      reason = "demarrage";
    } else if (ignitionChanged) {
      reason = g_ignition ? "contact mis" : "contact coupe";
    } else if (g_fix && !g_haveLastSentPos) {
      reason = "premier fix";
    } else if (moving && now - g_lastSendMs >= MIN_SEND_INTERVAL_S * 1000u &&
               TinyGPSPlus::distanceBetween(gps.location.lat(), gps.location.lng(),
                                            g_lastSentLat, g_lastSentLon) >= (double)DISTANCE_INTERVAL_M) {
      reason = "distance";                             // en mouvement : tous les X mètres
    } else if (now - g_lastSendMs >= STOP_INTERVAL_MIN * 60000u) {
      reason = "periodique";                           // à l'arrêt : toutes les X minutes
    }
  }
  g_firstLoop = false;

  if (reason != nullptr) enqueuePosition(capturePosition(), reason);
}

// Console sur un flux (USB ou Bluetooth) : lit une ligne, exécute, répond.
static void handleConsole(Stream& io, LineReader& reader, bool bluetooth) {
  String line;
  if (!reader.poll(io, line)) return;
  line.trim();
  if (line.length() == 0) return;

  const char*   source = bluetooth ? "Bluetooth" : "USB";
  const Command cmd    = parseCommand(line);
  if (cmd == Command::Unknown) logLine("CMD", "%s (%s) : commande inconnue", line.c_str(), source);
  else                         logLine("CMD", "%s (%s)", commandName(cmd), source);

  bool   reboot = false;
  String reply  = runCommand(cmd, false, reboot);
  reply.replace("\n", "\r\n");
  reply += "\r\n";
  consoleWrite(reply.c_str(), !bluetooth, bluetooth);   // la réponse ne va qu'à celui qui a demandé

  if (reboot) {
    btFlush(true);
    restartEsp();
  }
}

// ----------------------------------------------------------------------------
//  Tâche réseau : WiFi
// ----------------------------------------------------------------------------

static bool wifiUp() { return wifiEnabled() && WiFi.status() == WL_CONNECTED; }

// Lance une tentative de connexion.
static void wifiStart() {
  if (!wifiEnabled()) { logLine("NET", "WiFi desactive (WIFI_SSID vide)"); return; }
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  g_wifiTrying     = true;
  g_wifiTryStartMs = millis();
  logLine("NET", "WiFi : connexion a \"%s\"...", WIFI_SSID);
}

// Surveille le WiFi. Si une tentative échoue, il est éteint (ce qui libère de
// la mémoire et de l'énergie) et réessayé toutes les WIFI_RETRY_MIN minutes.
static void wifiMaintain() {
  if (!wifiEnabled()) return;
  const bool up = WiFi.status() == WL_CONNECTED;
  if (up != g_wifiWasUp) {
    g_wifiWasUp = up;
    const String ip = up ? WiFi.localIP().toString() : String("");
    stateLock();
    g_net.wifiUp = up;
    snprintf(g_net.ip, sizeof(g_net.ip), "%s", ip.c_str());
    stateUnlock();
    if (up) {
      logLine("NET", "WiFi connecte : %s", ip.c_str());
      g_wifiTrying = false;
    } else {                            // connexion perdue : l'ESP32 essaie de la retrouver tout seul
      logLine("NET", "WiFi perdu : passage sur les donnees mobiles");
      g_wifiTrying     = true;
      g_wifiTryStartMs = millis();
    }
  }
  if (up) return;
  if (g_wifiTrying) {
    if (millis() - g_wifiTryStartMs < WIFI_CONNECT_MS) return;
    g_wifiTrying = false;
    g_wifiNextMs = millis() + WIFI_RETRY_MIN * 60000u;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    logLine("NET", "WiFi indisponible : nouvel essai dans %lu min", (unsigned long)WIFI_RETRY_MIN);
  } else if (timeReached(g_wifiNextMs)) {
    wifiStart();
  }
}

// ----------------------------------------------------------------------------
//  Tâche réseau : SIM7600 et carte SIM
// ----------------------------------------------------------------------------

static void setModemState(ModemState state) {
  g_modemState = state;
  stateLock();
  g_net.modemUp = (state != ModemState::Offline);
  if (state != ModemState::Ready) {
    g_net.registered = false;
    g_net.signal     = 99;
  }
  if (state == ModemState::Offline) g_net.sim = SimState::Unknown;
  stateUnlock();
  if (state != ModemState::Ready) g_cellWasRegistered = false;
}

static void setSimState(SimState sim) {
  g_simState = sim;
  stateLock();
  g_net.sim = sim;
  stateUnlock();
}

// Lit la réponse complète d'une commande AT (jusqu'à OK ou ERROR).
static String readAtResponse(uint32_t timeoutMs) {
  String         resp;
  const uint32_t start      = millis();
  uint32_t       lastByteMs = start;
  while (millis() - start < timeoutMs && resp.length() < 16000) {
    while (SerialAT.available() > 0 && resp.length() < 16000) {
      resp += (char)SerialAT.read();
      lastByteMs = millis();
    }
    const bool finished = resp.endsWith("\r\nOK\r\n") || resp.indexOf("ERROR") >= 0;
    if (finished && millis() - lastByteMs >= 50) break;
    delay(5);
  }
  return resp;
}

// Demande au SIM7600 l'état de la carte SIM.
//   Ready   : carte présente et utilisable
//   Locked  : carte présente, en attente du code PIN (ou PUK)
//   Absent  : le module répond "SIM not inserted"
//   Unknown : pas encore lisible (module en cours de démarrage, carte illisible...)
static SimState querySim() {
  modem.sendAT(GF("+CMEE=2"));        // erreurs en clair, pour distinguer "pas de carte" des autres cas
  modem.waitResponse(1000L);
  modem.sendAT(GF("+CPIN?"));
  String resp = readAtResponse(3000);
#ifdef TINY_GSM_DEBUG
  modem.sendAT(GF("+CMEE=2"));
#else
  modem.sendAT(GF("+CMEE=0"));        // retour au réglage attendu par TinyGSM
#endif
  modem.waitResponse(1000L);

  resp.trim();
  resp.replace("\r\n", " ");
  DLOG("Carte SIM : AT+CPIN? -> %s", resp.c_str());
  resp.toLowerCase();
  if (resp.indexOf("+cpin: ready") >= 0) return SimState::Ready;
  if (resp.indexOf("sim pin") >= 0 || resp.indexOf("sim puk") >= 0) return SimState::Locked;
  if (resp.indexOf("not inserted") >= 0) return SimState::Absent;
  return SimState::Unknown;
}

// Pas de carte SIM utilisable : on le dit une fois, puis on ne revérifie que
// toutes les SIM_RECHECK_MIN minutes (le WiFi continue de fonctionner).
static void concludeNoSim(SimState sim, const char* what) {
  if (!g_simRecheck || sim != g_simState) {
    logLine("NET", "Carte SIM : %s", what);
    if (SIM_RECHECK_MIN > 0) {
      logLine("NET", "Pas de SMS ni de donnees mobiles (WiFi uniquement). Nouvelle verification toutes les %lu min.",
              (unsigned long)SIM_RECHECK_MIN);
    } else {
      logLine("NET", "Pas de SMS ni de donnees mobiles (WiFi uniquement) jusqu'au prochain redemarrage.");
    }
  } else {
    DLOG("Carte SIM : toujours %s", what);
  }
  setSimState(sim);
  setModemState(ModemState::NoSim);
  // Une carte lente à démarrer est rattrapée par une vérification 1 minute
  // après la première ; ensuite seulement toutes les SIM_RECHECK_MIN minutes.
  g_modemNextMs = millis() + (g_simRecheck ? SIM_RECHECK_MIN * 60000u : 60000u);
}

// Carte SIM prête : initialisation complète du SIM7600 et réglage des SMS.
static void modemBecomeReady() {
  if (!modem.init(nullptr)) {
    logLine("NET", "SIM7600 : initialisation echouee, nouvel essai dans %lu s", (unsigned long)MODEM_RETRY_S);
    setModemState(ModemState::Offline);
    g_modemNextMs = millis() + MODEM_RETRY_S * 1000u;
    return;
  }
  // SMS en mode texte, alphabet GSM, stockés sur la SIM puis lus par pollSms()
  modem.sendAT(GF("+CMGF=1"));                    modem.waitResponse(2000L);
  modem.sendAT(GF("+CSCS=\"GSM\""));              modem.waitResponse(2000L);
  modem.sendAT(GF("+CPMS=\"SM\",\"SM\",\"SM\"")); modem.waitResponse(5000L);
  modem.sendAT(GF("+CNMI=2,1,0,0,0"));            modem.waitResponse(2000L);

  if (prefs.isKey("badpin")) prefs.remove("badpin");
  setSimState(SimState::Ready);
  setModemState(ModemState::Ready);
  g_modemFailCount = 0;
  g_cellNextMs     = millis();
  g_lastSmsPollMs  = millis();
  logLine("NET", "Carte SIM : presente");
  logLine("NET", "SIM7600 pret (SMS actifs), recherche du reseau mobile...");
}

// Le SIM7600 redémarre : on le laisse tranquille, puis on le cherche souvent.
static void modemExpectReboot() {
  setModemState(ModemState::Offline);
  g_modemNextMs      = millis() + SIM_RESET_BOOT_MS;
  g_modemFastUntilMs = g_modemNextMs + MODEM_BOOT_WINDOW_MS;
  g_modemSilentCount = 0;
}

// Réinitialisation électrique par la broche RESET, si elle est branchée.
static bool modemHardReset() {
  if (SIM_RESET_PIN < 0) return false;
  logLine("NET", "SIM7600 : reinitialisation par la broche RESET (environ 30 s)...");
  digitalWrite(SIM_RESET_PIN, SIM_RESET_ACTIVE);
  delay(500);
  digitalWrite(SIM_RESET_PIN, SIM_RESET_ACTIVE == LOW ? HIGH : LOW);
  modemExpectReboot();
  return true;
}

// Redémarrage demandé par commande AT : ne marche que si le module répond.
static void modemSoftReset() {
  logLine("NET", "SIM7600 : redemarrage du module (environ 30 s)...");
  modem.sendAT(GF("+CRESET"));
  modem.waitResponse(10000L);
  modemExpectReboot();
}

// Débloque un SIM7600 allumé mais muet. Quand l'ESP32 redémarre au milieu d'un
// échange (bouton EN), le module, resté sous tension, peut attendre la suite
// d'un SMS ou de données : il prend alors nos commandes pour ce contenu.
static bool modemUnblock() {
  DLOG("SIM7600 : tentative de deblocage");
  SerialAT.write((uint8_t)0x1B);                       // Échap : abandonne un SMS en cours de saisie
  if (modem.testAT(600)) return true;
  for (int i = 0; i < 1600; i++) {                     // termine un envoi de données (1500 octets au plus)
    SerialAT.write((uint8_t)'\r');
    if (i % 200 == 199) delay(20);
  }
  if (modem.testAT(1500)) return true;
  delay(1100);                                         // sort du mode "données transparentes"
  SerialAT.print("+++");
  delay(1100);
  return modem.testAT(1000);
}

// Le SIM7600 ne répond pas (encore) : on le cherche, souvent pendant la
// première minute, puis seulement toutes les MODEM_RETRY_S secondes.
static void modemStepOffline() {
  if (!timeReached(g_modemNextMs)) return;
  const bool fast = !timeReached(g_modemFastUntilMs);
  g_modemNextMs = millis() + (fast ? MODEM_FAST_RETRY_MS : MODEM_RETRY_S * 1000u);

  bool answers = modem.testAT(1000);
  if (!answers) {
    if (g_modemSilentCount < 255) g_modemSilentCount++;
    // Déblocage dès le 2e essai sans réponse, puis broche RESET (si branchée) au 6e
    if (g_modemSilentCount >= 2 && (!g_modemUnblockDone || millis() - g_modemUnblockMs >= SIM_UNBLOCK_EVERY_MS)) {
      g_modemUnblockDone = true;
      answers            = modemUnblock();
      g_modemUnblockMs   = millis();
      if (answers) {
        logLine("NET", "SIM7600 : module debloque");
        g_modemNeedsReset = true;                      // on repart d'un état propre
      }
    } else if (SIM_RESET_PIN >= 0 && g_modemSilentCount >= 6 &&
               (g_modemHardMs == 0 || millis() - g_modemHardMs >= SIM_HARD_EVERY_MS)) {
      g_modemHardMs = millis() | 1u;
      modemHardReset();
      return;
    }
  }
  if (!answers) {
    if (!fast && !g_modemSilentLogged) {
      g_modemSilentLogged = true;
      logLine("NET", "SIM7600 : pas de reponse (verifier cablage, alimentation, SIM_BAUD). Nouvel essai toutes les %lu s.",
              (unsigned long)MODEM_RETRY_S);
    } else {
      DLOG("SIM7600 : pas de reponse");
    }
    return;
  }
  g_modemSilentLogged = false;
  g_modemSilentCount  = 0;

  if (g_modemNeedsReset) {              // après la commande reboot : on redémarre aussi le module
    g_modemNeedsReset = false;
    modemSoftReset();
    return;
  }

  modem.sendAT(GF("E0"));               // pas d'écho des commandes
  modem.waitResponse(1000L);
  logLine("NET", "SIM7600 detecte, recherche de la carte SIM...");
  setModemState(ModemState::CheckSim);
  g_simRecheck      = false;
  g_simCheckStartMs = millis();
  g_modemNextMs     = millis();
}

// Recherche de la carte SIM : une question par seconde pendant quelques
// secondes au plus, le temps que le module ait lu la carte.
static void modemStepCheckSim() {
  if (!timeReached(g_modemNextMs)) return;
  const SimState sim = querySim();

  if (sim == SimState::Ready) {
    modemBecomeReady();
    return;
  }
  if (sim == SimState::Locked) {
    if (SIM_PIN[0] == '\0') {
      concludeNoSim(SimState::Locked, "VERROUILLEE par un code PIN (renseigner SIM_PIN)");
      return;
    }
    // Un code PIN refusé n'est jamais renvoyé (même après un redémarrage) :
    // trois mauvais essais bloqueraient la carte.
    if (g_pinTried || refusedPin() == SIM_PIN) {
      prefs.putString("badpin", SIM_PIN);
      concludeNoSim(SimState::Locked, "code PIN REFUSE. Corriger SIM_PIN (aucun nouvel essai, pour ne pas bloquer la carte)");
      return;
    }
    g_pinTried = true;
    logLine("NET", "Carte SIM : envoi du code PIN");
    if (!modem.simUnlock(SIM_PIN)) {
      prefs.putString("badpin", SIM_PIN);
      concludeNoSim(SimState::Locked, "code PIN REFUSE. Corriger SIM_PIN (aucun nouvel essai, pour ne pas bloquer la carte)");
      return;
    }
    g_simCheckStartMs = millis();
    g_modemNextMs     = millis() + 2000u;
    return;
  }
  // Juste après le démarrage du module, on lui laisse quelques secondes pour
  // lire la carte ; lors d'une vérification périodique, "pas de carte" suffit.
  const bool definitive = (sim == SimState::Absent && g_simRecheck);
  if (!definitive && millis() - g_simCheckStartMs < SIM_DETECT_WINDOW_MS) {
    g_modemNextMs = millis() + 1000u;   // pas encore lisible : on redemande dans 1 s
    return;
  }
  concludeNoSim(SimState::Absent, sim == SimState::Absent ? "ABSENTE (aucune carte dans le module)"
                                                          : "NON DETECTEE (absente ou illisible)");
}

// Pas de carte SIM : nouvelle vérification de temps en temps seulement.
static void modemStepNoSim() {
  if (SIM_RECHECK_MIN == 0 && g_simRecheck) return;
  if (!timeReached(g_modemNextMs)) return;
  if (!modem.testAT(1000)) {
    logLine("NET", "SIM7600 : ne repond plus");
    setModemState(ModemState::Offline);
    g_modemNextMs      = millis() + MODEM_FAST_RETRY_MS;
    g_modemFastUntilMs = millis() + MODEM_BOOT_WINDOW_MS;
    return;
  }
  DLOG("Carte SIM : nouvelle verification");
  g_modemState      = ModemState::CheckSim;
  g_simRecheck      = true;
  g_simCheckStartMs = millis();
  g_modemNextMs     = millis();
}

// Enregistrement sur le réseau mobile et qualité du signal (pour "status").
static void cellInfoRefresh() {
  if (!timeReached(g_cellNextMs)) return;
  const bool registered = modem.isNetworkConnected();
  const int  signal     = modem.getSignalQuality();
  g_cellNextMs = millis() + (registered ? CELL_INFO_INTERVAL_MS : 5000u);
  stateLock();
  g_net.registered = registered;
  g_net.signal     = (int16_t)signal;
  stateUnlock();
  if (registered != g_cellWasRegistered) {
    g_cellWasRegistered = registered;
    if (registered) logLine("NET", "Reseau mobile : enregistre (signal %d/31)", signal);
    else            logLine("NET", "Reseau mobile : connexion perdue");
  } else {
    DLOG("Reseau mobile : %s, signal %d/31", registered ? "enregistre" : "non enregistre", signal);
  }
}

static void modemMaintain() {
  if (g_simResetAsked.exchange(false)) {               // commande "simreset"
    if (!modemHardReset()) {
      if (modem.testAT(1000) || modemUnblock()) {
        g_modemNeedsReset = false;
        modemSoftReset();
      } else {
        logLine("NET", "SIM7600 : aucune reponse, reinitialisation impossible (couper son alimentation, "
                       "ou brancher SIM_RESET_PIN)");
      }
    }
    return;
  }
  switch (g_modemState) {
    case ModemState::Offline:  modemStepOffline();  break;
    case ModemState::CheckSim: modemStepCheckSim(); break;
    case ModemState::NoSim:    modemStepNoSim();    break;
    case ModemState::Ready:    cellInfoRefresh();   break;
  }
}

// Ouvre la connexion de données mobiles si nécessaire.
static bool cellularDataReady() {
  if (g_modemState != ModemState::Ready) return false;
  if (!modem.isNetworkConnected()) {
    DLOG("4G : pas enregistre sur le reseau mobile");
    return false;
  }
  if (modem.isGprsConnected()) return true;
  logLine("NET", "4G : ouverture de la connexion de donnees (APN \"%s\")", APN);
  if (!modem.gprsConnect(APN, APN_USER, APN_PASS)) {
    logLine("NET", "4G : echec de la connexion de donnees (verifier l'APN et le forfait)");
    return false;
  }
  return true;
}

// ----------------------------------------------------------------------------
//  Tâche réseau : envoi au serveur Traccar
// ----------------------------------------------------------------------------

// Construit la requête OsmAnd : /?id=...&lat=...&lon=...&timestamp=...&ignition=true
// Sans fix, lat/lon sont omis : Traccar reprend alors la dernière position connue.
static String buildRequestPath(const Position& p) {
  String s = "/?id=";
  s += DEVICE_ID;
  if (p.epoch != 0) {
    s += "&timestamp=";
    s += String((unsigned long)p.epoch);
  }
  if (p.hasFix) {
    s += "&lat=";      s += String(p.lat, 6);
    s += "&lon=";      s += String(p.lon, 6);
    s += "&speed=";    s += String(p.speedKn, 2);
    s += "&bearing=";  s += String(p.course, 1);
    s += "&altitude="; s += String(p.altitude, 1);
    s += "&hdop=";     s += String(p.hdop, 2);
    s += "&sat=";      s += String((unsigned int)p.sats);
  }
  s += "&ignition=";
  s += p.ignition ? "true" : "false";
  return s;
}

// "serveur" ou "serveur:port" (le port habituel, 80 ou 443, est omis).
static String serverName() {
  String s = TRACCAR_HOST;
  if (TRACCAR_PORT != (TRACCAR_HTTPS ? 443 : 80)) s += ":" + String((unsigned int)TRACCAR_PORT);
  return s;
}

static String serverUrl() { return String(TRACCAR_HTTPS ? "https://" : "http://") + serverName(); }

// Envoie la requête sur une connexion déjà ouverte et renvoie le code HTTP
// de la réponse (200 = accepté), ou 0 s'il n'y a pas eu de réponse.
static int httpExchange(Client& client, const String& path) {
  String request = "POST ";
  request += path;
  request += " HTTP/1.1\r\nHost: ";
  request += serverName();
  request += "\r\nUser-Agent: esp32-tracker\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
  client.print(request);

  String         status;
  bool           gotLine = false;
  const uint32_t start   = millis();
  while (!gotLine && millis() - start < HTTP_TIMEOUT_MS) {
    while (client.available() > 0) {
      const char c = (char)client.read();
      if (c == '\n') { gotLine = true; break; }
      if (status.length() < 64) status += c;
    }
    if (!gotLine) {
      if (!client.connected() && client.available() <= 0) break;
      delay(10);
    }
  }
  client.stop();

  if (!gotLine || !status.startsWith("HTTP/")) return 0;
  const int space = status.indexOf(' ');
  if (space < 0) return 0;
  return (int)status.substring(space + 1, space + 4).toInt();
}

// Envoi HTTPS par le WiFi.
static int sendViaWifiHttps(const String& path) {
  DLOG("HTTPS : memoire libre=%lu, plus grand bloc=%lu octets", (unsigned long)ESP.getFreeHeap(),
       (unsigned long)ESP.getMaxAllocHeap());
  WiFiClientSecure client;
  client.setInsecure();                // connexion chiffrée, mais certificat du serveur non vérifié
  client.setHandshakeTimeout(15);      // secondes
  if (client.connect(TRACCAR_HOST, TRACCAR_PORT, 5000)) return httpExchange(client, path);
  char err[128] = "";
  client.lastError(err, sizeof(err));
  if (strstr(err, "llocation") != nullptr && !g_noMemLogged) {   // "Memory allocation failed"
    g_noMemLogged = true;
    logLine("NET", "HTTPS par le WiFi : memoire insuffisante (libre=%lu, plus grand bloc=%lu octets)",
            (unsigned long)ESP.getFreeHeap(), (unsigned long)ESP.getMaxAllocHeap());
  }
  DLOG("HTTPS : connexion impossible %s", err);
  return 0;
}

// Envoi par le WiFi. Renvoie le code HTTP, ou 0 si le serveur est injoignable.
static int sendViaWifi(const String& path) {
  if (TRACCAR_HTTPS) return sendViaWifiHttps(path);
  WiFiClient client;
  if (!client.connect(TRACCAR_HOST, TRACCAR_PORT, 5000)) return 0;
  return httpExchange(client, path);
}

// HTTPS par la 4G : TinyGSM ne le gère pas sur toutes ses versions, on utilise
// donc le client HTTPS intégré au SIM7600 (certificat du serveur non vérifié).
static int modemHttpsRequest(const String& url) {
  modem.sendAT(GF("+HTTPTERM"));       // ferme une session précédente éventuelle (erreur sans gravité)
  modem.waitResponse(2000L);
  modem.sendAT(GF("+CSSLCFG=\"sslversion\",0,4"));       modem.waitResponse(2000L);  // toutes versions de TLS
  modem.sendAT(GF("+CSSLCFG=\"authmode\",0,0"));         modem.waitResponse(2000L);
  modem.sendAT(GF("+CSSLCFG=\"ignorelocaltime\",0,1"));  modem.waitResponse(2000L);
  modem.sendAT(GF("+CSSLCFG=\"enableSNI\",0,1"));        // indispensable derrière un reverse proxy
  if (modem.waitResponse(2000L) != 1) DLOG("HTTPS 4G : SNI non pris en charge par ce SIM7600");

  int code = 0;
  modem.sendAT(GF("+HTTPINIT"));
  if (modem.waitResponse(10000L) != 1) {
    DLOG("HTTPS 4G : echec de AT+HTTPINIT");
    return 0;
  }
  modem.sendAT(GF("+HTTPPARA=\"SSLCFG\",0"));            modem.waitResponse(2000L);
  modem.sendAT(GF("+HTTPPARA=\"URL\",\""), url, GF("\""));
  if (modem.waitResponse(5000L) == 1) {
    modem.sendAT(GF("+HTTPACTION=0"));                    // 0 = GET
    if (modem.waitResponse(5000L) == 1 && modem.waitResponse(40000L, GF("+HTTPACTION:")) == 1) {
      String         line;                               // " 0,<code>,<taille>"
      const uint32_t start = millis();
      while (millis() - start < 1000) {
        if (SerialAT.available() <= 0) { delay(2); continue; }
        const char c = (char)SerialAT.read();
        if (c == '\n') break;
        line += c;
      }
      const int comma = line.indexOf(',');
      if (comma >= 0) code = (int)line.substring(comma + 1).toInt();
    }
  }
  modem.sendAT(GF("+HTTPTERM"));
  modem.waitResponse(5000L);
  if (code >= 600) {                   // 7xx : erreurs internes du SIM7600, pas du serveur
    DLOG("HTTPS 4G : erreur %d du SIM7600", code);
    code = 0;
  }
  return code;
}

// Envoi par les données mobiles. Même valeur de retour que sendViaWifi().
static int sendViaCellular(const String& path) {
  if (TRACCAR_HTTPS) return modemHttpsRequest(serverUrl() + path);
  if (!gsmClient.connect(TRACCAR_HOST, TRACCAR_PORT, 20)) return 0;
  return httpExchange(gsmClient, path);
}

// Envoie une position : WiFi en priorité, sinon données mobiles.
static SendResult sendToTraccar(const Position& p) {
  const String   path  = buildRequestPath(p);
  const String   url   = serverUrl() + path;
  const uint32_t start = millis();
  int            code  = 0;
  const char*    via   = "";

  DLOG("Envoi : %s", url.c_str());
  if (wifiUp()) {
    via = "WiFi";
    code = sendViaWifi(path);
    if (code == 0) DLOG("Serveur injoignable par le WiFi, essai par les donnees mobiles");
  }
  if (code == 0 && cellularDataReady()) {
    via = "4G";
    code = sendViaCellular(path);
  }
  DLOG("Reponse : HTTP %d via %s en %lu ms", code, via[0] != '\0' ? via : "aucun reseau",
       (unsigned long)(millis() - start));

  stateLock();
  g_net.everSent   = true;
  g_net.lastSendMs = millis();
  g_net.lastHttp   = (int16_t)code;
  snprintf(g_net.lastVia, sizeof(g_net.lastVia), "%s", via);
  snprintf(g_net.lastUrl, sizeof(g_net.lastUrl), "%s", url.c_str());
  stateUnlock();

  if (code >= 200 && code < 300) {
    if (g_failStreak > 0) logLine("NET", "Connexion retablie apres %lu echec(s)", (unsigned long)g_failStreak);
    g_failStreak = 0;
    const unsigned waiting = (unsigned)uxQueueMessagesWaiting(g_outbox);
    if (waiting > 0) logLine("NET", "Position envoyee via %s (HTTP %d), encore %u en attente", via, code, waiting);
    else             logLine("NET", "Position envoyee via %s (HTTP %d)", via, code);
    return SendResult::Sent;
  }
  if (code >= 400 && code < 500) {
    logLine("NET", "Position REFUSEE par le serveur (HTTP %d) : verifier l'identifiant \"%s\" dans Traccar, "
                   "ainsi que TRACCAR_HTTPS et TRACCAR_PORT", code, DEVICE_ID);
    return SendResult::Drop;
  }

  // Échec : on le dit une fois, les essais suivants ne s'affichent qu'en mode debug.
  String reason;
  if (via[0] == '\0')  reason = "aucun reseau disponible";
  else if (code == 0)  reason = String("pas de reponse du serveur via ") + via;
  else if (code >= 300 && code < 400)
    reason = String("redirection du serveur, HTTP ") + String(code) + ", verifier TRACCAR_HTTPS et TRACCAR_PORT";
  else                 reason = String("erreur du serveur, HTTP ") + String(code);
  if (via[0] == '\0' && millis() < NET_STARTUP_GRACE_MS) {
    DLOG("Envoi en attente : le reseau n'est pas encore pret");   // normal juste après le démarrage
    return SendResult::Retry;
  }
  if (g_failStreak == 0) {
    logLine("NET", "Envoi impossible (%s) : positions gardees en memoire, nouvel essai toutes les %lu s",
            reason.c_str(), (unsigned long)(SEND_RETRY_MS / 1000u));
  } else {
    DLOG("Envoi impossible (%s), echec no %lu", reason.c_str(), (unsigned long)(g_failStreak + 1));
  }
  g_failStreak++;
  return SendResult::Retry;
}

// Envoie les positions en attente, une par une, dans l'ordre.
static void processOutbox() {
  if (!g_hasPending) {
    if (xQueueReceive(g_outbox, &g_pending, 0) != pdTRUE) return;
    g_hasPending = true;
  }
  if (g_retryWait && millis() - g_lastFailMs < SEND_RETRY_MS) return;

  if (sendToTraccar(g_pending) == SendResult::Retry) {
    g_retryWait  = true;
    g_lastFailMs = millis();
  } else {
    g_hasPending = false;
    g_retryWait  = false;
  }
}

// ----------------------------------------------------------------------------
//  Tâche réseau : SMS
// ----------------------------------------------------------------------------

// Traite un SMS reçu : le supprime de la SIM, exécute la commande, répond par SMS.
static void handleSms(int smsIndex, const String& sender, const String& text) {
  // Suppression AVANT l'exécution : un SMS "reboot" ne doit jamais être relu.
  modem.sendAT(GF("+CMGD="), smsIndex);
  modem.waitResponse(5000L);

  if (SMS_ALLOWED_NUMBER[0] != '\0' && !sameNumber(sender, SMS_ALLOWED_NUMBER)) {
    logLine("SMS", "Message de %s ignore (numero non autorise)", sender.c_str());
    return;
  }
  const Command cmd = parseCommand(text);
  if (cmd == Command::Unknown) {
    // Pas de réponse aux SMS qui ne sont pas des commandes (messages de
    // l'opérateur, publicités...) pour ne pas envoyer de SMS inutiles.
    logLine("SMS", "Message de %s ignore (pas une commande) : \"%s\"", sender.c_str(), text.c_str());
    return;
  }
  logLine("CMD", "%s (SMS %s)", commandName(cmd), sender.c_str());

  bool   reboot = false;
  String reply  = runCommand(cmd, true, reboot);
  if (looksLikePhoneNumber(sender)) {
    if (reply.length() > 160) reply = reply.substring(0, 160);
    const bool sent = modem.sendSMS(sender, reply);
    if (sent) logLine("SMS", "Reponse envoyee a %s", sender.c_str());
    else      logLine("SMS", "ECHEC de l'envoi de la reponse a %s", sender.c_str());
    reply.replace("\n", " | ");
    DLOG("Texte du SMS : %s", reply.c_str());
  }
  if (reboot) restartEsp();
}

// Lit les SMS non lus stockés sur la SIM.
static void pollSms() {
  modem.sendAT(GF("+CMGF=1"));                // (re)passe en mode texte, sert aussi de test de présence
  if (modem.waitResponse(2000L) != 1) {
    if (++g_modemFailCount >= 3) {
      logLine("NET", "SIM7600 : ne repond plus");
      g_modemFailCount = 0;
      setModemState(ModemState::Offline);
      g_modemNextMs      = millis() + MODEM_FAST_RETRY_MS;
      g_modemFastUntilMs = millis() + MODEM_BOOT_WINDOW_MS;
    }
    return;
  }
  g_modemFailCount = 0;

  // Réponse : une ligne d'en-tête par SMS, suivie du texte du SMS
  //   +CMGL: <index>,"REC UNREAD","<numéro>","","<date>"
  //   <texte>
  modem.sendAT(GF("+CMGL=\"REC UNREAD\""));
  const String resp = readAtResponse(10000);

  int    smsIndex = -1;
  String sender;
  String text;
  int    pos = 0;
  const int len = (int)resp.length();
  while (pos < len) {
    int eol = resp.indexOf('\n', pos);
    if (eol < 0) eol = len;
    String line = resp.substring(pos, eol);
    line.trim();
    pos = eol + 1;

    if (line.startsWith("+CMGL:")) {
      if (smsIndex >= 0) handleSms(smsIndex, sender, text);
      smsIndex = (int)line.substring(6).toInt();
      const int q1 = line.indexOf('"');
      const int q2 = (q1 >= 0) ? line.indexOf('"', q1 + 1) : -1;
      const int q3 = (q2 >= 0) ? line.indexOf('"', q2 + 1) : -1;
      const int q4 = (q3 >= 0) ? line.indexOf('"', q3 + 1) : -1;
      sender = (q4 > q3 && q3 >= 0) ? line.substring(q3 + 1, q4) : String("");
      text   = "";
    } else if (smsIndex >= 0 && text.length() == 0 && line.length() > 0 && line != "OK") {
      text = line;                             // première ligne du SMS = la commande
    }
  }
  if (smsIndex >= 0) handleSms(smsIndex, sender, text);
}

// ----------------------------------------------------------------------------
//  Tâche réseau : boucle principale
// ----------------------------------------------------------------------------

static void netSetup() {
  wifiStart();
}

static void netLoop() {
  wifiMaintain();
  modemMaintain();
  processOutbox();
  if (g_modemState == ModemState::Ready && millis() - g_lastSmsPollMs >= SMS_POLL_INTERVAL_MS) {
    g_lastSmsPollMs = millis();
    pollSms();
  }
  if (g_debug && millis() - g_netDebugMs >= 30000) {
    g_netDebugMs = millis();
    logLine("DBG", "Reseau : WiFi=%s (%d dBm), file=%u, memoire libre=%lu octets",
            wifiUp() ? "OK" : "NON", wifiUp() ? (int)WiFi.RSSI() : 0,
            (unsigned)uxQueueMessagesWaiting(g_outbox) + (g_hasPending ? 1u : 0u),
            (unsigned long)ESP.getFreeHeap());
  }
}

static void networkTask(void*) {
  netSetup();
  for (;;) {
    netLoop();
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

// ----------------------------------------------------------------------------
//  setup() et loop()
// ----------------------------------------------------------------------------

void setup() {
  Serial.begin(115200);
  delay(200);

  g_logMutex   = xSemaphoreCreateMutex();
  g_stateMutex = xSemaphoreCreateMutex();
  g_outbox     = xQueueCreate(OUTBOX_SIZE, sizeof(Position));
  g_net.signal = 99;

  pinMode(LED_PIN, OUTPUT);
  digitalWrite(LED_PIN, LOW);
  pinMode(IGNITION_PIN, IGNITION_ACTIVE_HIGH ? INPUT_PULLDOWN : INPUT_PULLUP);
  g_ignRaw        = readIgnitionRaw();
  g_ignition      = g_ignRaw;
  g_ignRawSinceMs = millis();
  g_live.ignition = g_ignition;

  prefs.begin("tracker", false);
  g_paused = prefs.getBool("paused", false);

  SerialGPS.setRxBufferSize(1024);
  SerialGPS.begin(GPS_BAUD, SERIAL_8N1, GPS_UART_RX_PIN, GPS_UART_TX_PIN);
  SerialAT.setRxBufferSize(2048);
  SerialAT.begin(SIM_BAUD, SERIAL_8N1, SIM_UART_RX_PIN, SIM_UART_TX_PIN);
  if (SIM_RESET_PIN >= 0) {
    digitalWrite(SIM_RESET_PIN, SIM_RESET_ACTIVE == LOW ? HIGH : LOW);
    pinMode(SIM_RESET_PIN, SIM_RESET_ACTIVE == LOW ? OUTPUT_OPEN_DRAIN : OUTPUT);
    digitalWrite(SIM_RESET_PIN, SIM_RESET_ACTIVE == LOW ? HIGH : LOW);
  }
  btSetup();

  // Récapitulatif de démarrage
  logLine("SYS", "=== Tracker GPS Traccar ===");
  logLine("SYS", "Serveur : %s://%s:%u | Identifiant : %s", TRACCAR_HTTPS ? "https" : "http", TRACCAR_HOST,
          (unsigned int)TRACCAR_PORT, DEVICE_ID);
  if (TRACCAR_HTTPS ? (TRACCAR_PORT == 80 || TRACCAR_PORT == 5055) : (TRACCAR_PORT == 443)) {
    logLine("SYS", "ATTENTION : le port %u ne correspond pas a %s, verifier TRACCAR_HTTPS et TRACCAR_PORT",
            (unsigned int)TRACCAR_PORT, TRACCAR_HTTPS ? "HTTPS" : "HTTP");
  }
  logLine("SYS", "Envoi : tous les %lu m en mouvement, toutes les %lu min a l'arret",
          (unsigned long)DISTANCE_INTERVAL_M, (unsigned long)STOP_INTERVAL_MIN);
  logLine("SYS", "Bluetooth : %s | Debug : %s", BT_NAME[0] != '\0' ? BT_NAME : "DESACTIVE", g_debug ? "OUI" : "NON");
  if (BT_NAME[0] != '\0' && BT_PASSKEY == 123456) {
    logLine("SYS", "ATTENTION : code Bluetooth par defaut (123456), changer BT_PASSKEY");
  }
  logLine("SYS", "Pause au demarrage : %s | Contact : %s", g_paused ? "OUI" : "NON", g_ignition ? "ON" : "OFF");
  logLine("SYS", "Pret. Tapez help dans la console.");

  // Après un redémarrage demandé par commande, on redémarre aussi le SIM7600.
  g_modemNeedsReset = (esp_reset_reason() == ESP_RST_SW);

  // Tâche réseau sur le même coeur que loop(), même priorité (12 ko de pile, à cause du HTTPS).
  xTaskCreatePinnedToCore(networkTask, "reseau", 12288, nullptr, 1, nullptr, ARDUINO_RUNNING_CORE);
}

void loop() {
  feedGps();
  updateClock();
  updateFix();
  gpsDiagnostics();
  const bool ignitionChanged = updateIgnition();
  updateLiveState();
  checkTriggers(ignitionChanged);
  handleConsole(Serial, g_usbReader, false);
  btMaintain();
  if (SerialBT.hasClient()) handleConsole(SerialBT, g_btReader, true);
  btFlush(false);
  delay(5);
}
