<h1>Traceur GPS : ESP32 + NEO-6M + SIM7600 vers Traccar</h1>
<p>Ce tracker lit la position de la voiture par GPS et l&#39;envoie à un serveur <a href="https://www.traccar.org/" rel="nofollow">Traccar</a>, par WiFi quand il est disponible, sinon par les données mobiles (4G). Il se pilote par SMS, Bluetooth ou port série USB.</p>
<h2>Sommaire</h2>
<ol>
<li><a href="#fonctionnement-en-bref" rel="nofollow">Fonctionnement en bref</a></li>
<li><a href="#mat%C3%A9riel-et-c%C3%A2blage" rel="nofollow">Matériel et câblage</a></li>
<li><a href="#installation" rel="nofollow">Installation</a></li>
<li><a href="#configuration" rel="nofollow">Configuration</a></li>
<li><a href="#commandes" rel="nofollow">Commandes</a></li>
<li><a href="#console-bluetooth" rel="nofollow">Console Bluetooth</a></li>
<li><a href="#journal-de-la-console" rel="nofollow">Journal de la console</a></li>
<li><a href="#fonctionnement-d%C3%A9taill%C3%A9" rel="nofollow">Fonctionnement détaillé</a></li>
<li><a href="#s%C3%A9curit%C3%A9" rel="nofollow">Sécurité</a></li>
<li><a href="#d%C3%A9pannage" rel="nofollow">Dépannage</a></li>
</ol>
<h2>Fonctionnement en bref</h2>
<table>
<thead>
<tr>
<th>Situation</th>
<th>Ce que fait le tracker</th>
</tr>
</thead>
<tbody>
<tr>
<td>Démarrage</td>
<td>Envoie son état, puis la position dès le premier fix GPS</td>
</tr>
<tr>
<td>La voiture roule</td>
<td>Une position tous les <code>DISTANCE_INTERVAL_M</code> mètres (100 m)</td>
</tr>
<tr>
<td>La voiture est à l&#39;arrêt</td>
<td>Une position toutes les <code>STOP_INTERVAL_MIN</code> minutes (5 min)</td>
</tr>
<tr>
<td>Contact mis ou coupé</td>
<td>Envoi immédiat, avec l&#39;état du contact</td>
</tr>
<tr>
<td>WiFi disponible</td>
<td>Envoi par le WiFi</td>
</tr>
<tr>
<td>Pas de WiFi, ou serveur injoignable par le WiFi</td>
<td>Envoi par la 4G</td>
</tr>
<tr>
<td>Aucun réseau</td>
<td>Garde les 50 dernières positions et les envoie plus tard, avec leur heure d&#39;origine</td>
</tr>
</tbody>
</table>
<p>La LED intégrée est allumée quand le GPS a un fix, éteinte sinon.</p>
<h2>Matériel et câblage</h2>
<ul>
<li>ESP32-WROOM (ESP32 Dev Module)</li>
<li>Récepteur GPS u-blox NEO-6M</li>
<li>Module SIM7600 avec carte SIM (SMS + données)</li>
</ul>
<table>
<thead>
<tr>
<th>Module</th>
<th>Broche du module</th>
<th>Broche ESP32</th>
</tr>
</thead>
<tbody>
<tr>
<td>NEO-6M</td>
<td>TX</td>
<td>GPIO16</td>
</tr>
<tr>
<td>NEO-6M</td>
<td>RX</td>
<td>GPIO17</td>
</tr>
<tr>
<td>SIM7600</td>
<td>TX</td>
<td>GPIO4</td>
</tr>
<tr>
<td>SIM7600</td>
<td>RX</td>
<td>GPIO5</td>
</tr>
<tr>
<td>SIM7600</td>
<td>RESET (facultatif)</td>
<td>au choix, à indiquer dans <code>SIM_RESET_PIN</code></td>
</tr>
<tr>
<td>Voiture</td>
<td>+ après contact, <strong>ramené à 3,3 V</strong></td>
<td>GPIO23</td>
</tr>
</tbody>
</table>
<blockquote>
<p><strong>Attention</strong></p>
<ul>
<li>Ne jamais brancher le 12 V directement sur GPIO23 : l&#39;ESP32 serait détruit. Passer par un pont diviseur (10 kΩ / 3,3 kΩ) avec une diode Zener 3,3 V, ou par un optocoupleur.</li>
<li>Le SIM7600 consomme jusqu&#39;à 2 A en pointe : il lui faut sa propre alimentation.</li>
<li>Toutes les masses (ESP32, GPS, SIM7600, voiture) doivent être reliées.</li>
</ul>
</blockquote>
<h2>Installation</h2>
<ol>
<li>Dans l&#39;IDE Arduino, installer le paquet de cartes <strong>esp32</strong> d&#39;Espressif, version 3.x.</li>
<li>Installer les bibliothèques (Gestionnaire de bibliothèques) :
<ul>
<li><strong>TinyGPSPlus</strong> de Mikal Hart</li>
<li><strong>TinyGSM</strong> de Volodymyr Shymanskyy (0.12.0 ou plus récente)</li>
<li><strong>NimBLE-Arduino</strong> de h2zero (version 2.x)</li>
</ul>
</li>
<li>Menu Outils :
<ul>
<li>Type de carte : <strong>ESP32 Dev Module</strong></li>
<li>Partition Scheme : <strong>Huge APP (3MB No OTA/1MB SPIFFS)</strong></li>
</ul>
</li>
<li>Remplir le bloc <code>CONFIGURATION</code> en haut du fichier <code>.ino</code>.</li>
<li>Dans Traccar, créer un appareil dont le champ <strong>Identifiant</strong> est exactement <code>DEVICE_ID</code>.</li>
<li>Téléverser, puis ouvrir le moniteur série à <strong>115200 bauds</strong>.</li>
</ol>
<h2>Configuration</h2>
<p>Tout se règle en haut du fichier <code>.ino</code>.</p>
<h3>Réseau</h3>
<table>
<thead>
<tr>
<th>Variable</th>
<th>Rôle</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>WIFI_SSID</code>, <code>WIFI_PASSWORD</code></td>
<td>Réseau WiFi. <code>WIFI_SSID = &#34;&#34;</code> désactive le WiFi</td>
</tr>
<tr>
<td><code>WIFI_RETRY_MIN</code></td>
<td>Minutes entre deux tentatives quand le WiFi est absent (15)</td>
</tr>
<tr>
<td><code>APN</code>, <code>APN_USER</code>, <code>APN_PASS</code></td>
<td>Accès aux données mobiles de l&#39;opérateur</td>
</tr>
<tr>
<td><code>SIM_PIN</code></td>
<td>Code PIN de la carte SIM, <code>&#34;&#34;</code> s&#39;il est désactivé</td>
</tr>
</tbody>
</table>
<h3>Serveur Traccar</h3>
<table>
<thead>
<tr>
<th>Variable</th>
<th>Rôle</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>TRACCAR_HOST</code></td>
<td>Adresse du serveur, sans <code>http://</code> ni <code>https://</code></td>
</tr>
<tr>
<td><code>TRACCAR_HTTPS</code></td>
<td><code>true</code> = HTTPS (chiffré), <code>false</code> = HTTP (en clair)</td>
</tr>
<tr>
<td><code>TRACCAR_PORT</code></td>
<td>Port, à accorder avec le protocole (voir ci-dessous)</td>
</tr>
<tr>
<td><code>DEVICE_ID</code></td>
<td>Identifiant de l&#39;appareil dans Traccar</td>
</tr>
</tbody>
</table>
<table>
<thead>
<tr>
<th>Installation du serveur</th>
<th><code>TRACCAR_HTTPS</code></th>
<th><code>TRACCAR_PORT</code></th>
</tr>
</thead>
<tbody>
<tr>
<td>Reverse proxy en HTTPS (conseillé)</td>
<td><code>true</code></td>
<td>443</td>
</tr>
<tr>
<td>Reverse proxy en HTTP</td>
<td><code>false</code></td>
<td>80</td>
</tr>
<tr>
<td>Traccar en direct</td>
<td><code>false</code></td>
<td>5055</td>
</tr>
</tbody>
</table>
<p>Le reverse proxy doit renvoyer vers le port <strong>5055</strong> de Traccar (protocole OsmAnd), pas vers 8082 (interface web).</p>
<h3>Fréquence d&#39;envoi</h3>
<table>
<thead>
<tr>
<th>Variable</th>
<th>Rôle</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>DISTANCE_INTERVAL_M</code></td>
<td>Distance entre deux envois en roulant (100 m)</td>
</tr>
<tr>
<td><code>STOP_INTERVAL_MIN</code></td>
<td>Temps entre deux envois à l&#39;arrêt (5 min)</td>
</tr>
<tr>
<td><code>MOVING_SPEED_KMH</code></td>
<td>Vitesse à partir de laquelle la voiture « roule » (5 km/h) ; évite les faux déplacements dus à la dérive du GPS</td>
</tr>
<tr>
<td><code>MIN_SEND_INTERVAL_S</code></td>
<td>Délai minimum entre deux envois en roulant (5 s), 0 = aucun</td>
</tr>
</tbody>
</table>
<h3>Console</h3>
<table>
<thead>
<tr>
<th>Variable</th>
<th>Rôle</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>BT_NAME</code></td>
<td>Nom Bluetooth. <code>&#34;&#34;</code> désactive le Bluetooth</td>
</tr>
<tr>
<td><code>BT_PASSKEY</code></td>
<td><strong>Code Bluetooth à 6 chiffres, à changer.</strong> Ne doit pas commencer par 0</td>
</tr>
<tr>
<td><code>BT_SHOW_LOG</code></td>
<td><code>true</code> = le journal s&#39;affiche aussi en Bluetooth ; <code>false</code> = seulement les réponses</td>
</tr>
<tr>
<td><code>SMS_ALLOWED_NUMBER</code></td>
<td>Seul numéro autorisé à envoyer des commandes par SMS. <code>&#34;&#34;</code> = tous</td>
</tr>
<tr>
<td><code>DEBUG_MODE</code></td>
<td>Mode debug au démarrage</td>
</tr>
</tbody>
</table>
<h3>SIM7600</h3>
<table>
<thead>
<tr>
<th>Variable</th>
<th>Rôle</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>SIM_RESET_PIN</code></td>
<td>GPIO relié à la broche RESET du SIM7600, <code>-1</code> si non branchée</td>
</tr>
<tr>
<td><code>SIM_RESET_ACTIVE</code></td>
<td><code>LOW</code> = relié directement, <code>HIGH</code> = à travers un transistor</td>
</tr>
<tr>
<td><code>MODEM_RETRY_S</code></td>
<td>Secondes entre deux essais si le module ne répond pas (60)</td>
</tr>
<tr>
<td><code>SIM_RECHECK_MIN</code></td>
<td>Minutes entre deux vérifications s&#39;il n&#39;y a pas de carte SIM (10), 0 = jamais</td>
</tr>
</tbody>
</table>
<h2>Commandes</h2>
<p>Les mêmes commandes marchent par SMS, Bluetooth et USB. Majuscules et minuscules sont acceptées.</p>
<table>
<thead>
<tr>
<th>Commande</th>
<th>Effet</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>send</code></td>
<td>Envoie la position au serveur tout de suite, même en pause</td>
</tr>
<tr>
<td><code>position</code></td>
<td>Donne les coordonnées, la vitesse, l&#39;état du contact et un lien Google Maps</td>
</tr>
<tr>
<td><code>status</code></td>
<td>Donne l&#39;état complet du tracker</td>
</tr>
<tr>
<td><code>pause</code></td>
<td>Arrête l&#39;envoi automatique. Reste actif après un redémarrage</td>
</tr>
<tr>
<td><code>resume</code></td>
<td>Reprend l&#39;envoi et envoie une position</td>
</tr>
<tr>
<td><code>simreset</code></td>
<td>Réinitialise le SIM7600 (environ 30 s sans SMS ni 4G)</td>
</tr>
<tr>
<td><code>reboot</code></td>
<td>Redémarre l&#39;ESP32 et le SIM7600</td>
</tr>
<tr>
<td><code>debug on</code></td>
<td>Active le mode debug</td>
</tr>
<tr>
<td><code>debug off</code></td>
<td>Désactive le mode debug</td>
</tr>
<tr>
<td><code>debug</code></td>
<td>Indique si le mode debug est actif</td>
</tr>
<tr>
<td><code>help</code></td>
<td>Liste des commandes</td>
</tr>
</tbody>
</table>
<p><strong>Par SMS :</strong> envoyer la commande seule dans le message. La réponse arrive par SMS, raccourcie à 160 caractères. Les SMS qui ne sont pas des commandes (opérateur, publicité) sont ignorés et supprimés de la carte SIM.</p>
<p><strong><code>debug on</code> / <code>debug off</code></strong> durent jusqu&#39;au redémarrage : le tracker reprend ensuite la valeur de <code>DEBUG_MODE</code>.</p>
<h3>Lire la réponse de <code>status</code></h3>
<table>
<thead>
<tr>
<th>Ligne</th>
<th>Signification</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>Fix</code>, <code>Sat</code></td>
<td>Position GPS valide ou non, nombre de satellites</td>
</tr>
<tr>
<td><code>Contact</code></td>
<td>État du contact de la voiture</td>
</tr>
<tr>
<td><code>WiFi</code>, <code>IP</code></td>
<td>Connexion WiFi et adresse</td>
</tr>
<tr>
<td><code>Modem</code></td>
<td>Le SIM7600 répond ou non</td>
</tr>
<tr>
<td><code>SIM</code></td>
<td><code>OUI</code>, <code>NON</code>, <code>VERROUILLEE</code> (code PIN) ou <code>?</code> (inconnu)</td>
</tr>
<tr>
<td><code>Reseau mobile</code></td>
<td>Enregistré ou non, avec le signal sur 31</td>
</tr>
<tr>
<td><code>File d&#39;attente</code></td>
<td>Positions en attente d&#39;envoi</td>
</tr>
<tr>
<td><code>Dernier envoi</code>, <code>Dernier lien envoye</code></td>
<td>Résultat et adresse du dernier envoi à Traccar</td>
</tr>
<tr>
<td><code>Bluetooth</code></td>
<td><code>OK</code>, <code>OK (connecte)</code>, <code>BLOQUE 15 MIN</code>, <code>NON</code> ou <code>DESACTIVE</code></td>
</tr>
<tr>
<td><code>Memoire libre</code></td>
<td>RAM encore disponible</td>
</tr>
</tbody>
</table>
<h2>Console Bluetooth</h2>
<p>Le tracker utilise le Bluetooth basse consommation (BLE), beaucoup plus économe en mémoire que le Bluetooth classique. Il faut donc une appli de terminal <strong>BLE</strong>.</p>
<p><strong>Avec « Serial Bluetooth Terminal » (Android) :</strong></p>
<ol>
<li>Si l&#39;ancien tracker est encore associé au téléphone, le supprimer dans les réglages Bluetooth.</li>
<li>Dans l&#39;appli : menu → Devices → onglet <strong>Bluetooth LE</strong> → Scan → choisir <code>Tracker-GPS</code>.</li>
<li>Saisir le code <code>BT_PASSKEY</code> quand le téléphone le demande.</li>
<li>Taper <code>help</code>.</li>
</ol>
<p>Le téléphone est ensuite mémorisé : le code n&#39;est plus demandé. Les dernières lignes du journal s&#39;affichent à la connexion.</p>
<p><strong>Si vous changez <code>BT_PASSKEY</code></strong>, tous les téléphones devront ressaisir le code. Supprimer d&#39;abord le tracker dans les réglages Bluetooth du téléphone.</p>
<p>Pour une autre appli, le service est le « Nordic UART » :</p>
<table>
<thead>
<tr>
<th>Élément</th>
<th>UUID</th>
</tr>
</thead>
<tbody>
<tr>
<td>Service</td>
<td><code>6E400001-B5A3-F393-E0A9-E50E24DCCA9E</code></td>
</tr>
<tr>
<td>Écriture (vers le tracker)</td>
<td><code>6E400002-B5A3-F393-E0A9-E50E24DCCA9E</code></td>
</tr>
<tr>
<td>Notification (depuis le tracker)</td>
<td><code>6E400003-B5A3-F393-E0A9-E50E24DCCA9E</code></td>
</tr>
</tbody>
</table>
<h2>Journal de la console</h2>
<table>
<thead>
<tr>
<th>En-tête</th>
<th>Contenu</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>[SYS]</code></td>
<td>Démarrage, contact, Bluetooth, positions à envoyer</td>
</tr>
<tr>
<td><code>[GPS]</code></td>
<td>Récepteur GPS</td>
</tr>
<tr>
<td><code>[NET]</code></td>
<td>WiFi, SIM7600, serveur</td>
</tr>
<tr>
<td><code>[SMS]</code></td>
<td>SMS reçus et envoyés</td>
</tr>
<tr>
<td><code>[CMD]</code></td>
<td>Commande reçue, avec sa source : <code>[CMD] help (USB)</code></td>
</tr>
<tr>
<td><code>[DBG]</code></td>
<td>Détails, en mode debug seulement</td>
</tr>
</tbody>
</table>
<h2>Fonctionnement détaillé</h2>
<h3>WiFi</h3>
<p>Le tracker essaie de se connecter pendant 20 s au démarrage. En cas d&#39;échec, il éteint le WiFi, ce qui libère de la mémoire, et réessaie toutes les 15 minutes. Si une connexion établie est perdue, il cherche à la retrouver pendant 20 s, puis applique la même règle.</p>
<p>En rentrant chez vous, le WiFi peut donc mettre jusqu&#39;à 15 minutes à revenir. La 4G assure les envois entre-temps. La commande <code>reboot</code> force un essai immédiat.</p>
<h3>SIM7600</h3>
<ul>
<li><strong>Module muet :</strong> essai toutes les 5 s pendant la première minute, puis toutes les 60 s.</li>
<li><strong>Déblocage automatique :</strong> si l&#39;ESP32 redémarre par son bouton au milieu d&#39;un échange, le SIM7600, resté sous tension, peut attendre la suite d&#39;un SMS ou de données. Au deuxième essai sans réponse, le tracker termine ces échanges, puis redémarre le module.</li>
<li><strong>Broche RESET :</strong> si <code>SIM_RESET_PIN</code> est branchée et que le module reste muet, le tracker lui envoie une impulsion, au plus toutes les 10 minutes. C&#39;est la seule solution si le module est complètement figé.</li>
<li><strong>Sans carte SIM :</strong> nouvelle vérification après 1 minute, puis toutes les 10 minutes.</li>
<li><strong>Code PIN refusé :</strong> il n&#39;est jamais renvoyé, pour ne pas bloquer la carte.</li>
</ul>
<h3>Envoi au serveur</h3>
<p>Les positions partent dans l&#39;ordre, une par une. En cas d&#39;échec, le tracker réessaie toutes les 10 s. Si le serveur refuse une position (HTTP 4xx), elle est abandonnée. Au-delà de 50 positions en attente, la plus ancienne est supprimée. La file est perdue en cas de coupure de courant.</p>
<p>Le protocole est OsmAnd, le même que l&#39;appli Traccar Client :</p>
<pre><code>https://serveur/?id=voiture-esp32&amp;timestamp=...&amp;lat=...&amp;lon=...&amp;speed=...&amp;bearing=...&amp;altitude=...&amp;hdop=...&amp;sat=...&amp;ignition=true
</code></pre>
<p><code>speed</code> est en nœuds. <code>ignition</code> indique le contact. Sans fix GPS, <code>lat</code> et <code>lon</code> sont omis et Traccar garde la dernière position connue.</p>
<p>En WiFi, l&#39;ESP32 chiffre lui-même le HTTPS. En 4G, c&#39;est le SIM7600 qui s&#39;en charge.</p>
<h2>Sécurité</h2>
<ul>
<li><strong>Bluetooth :</strong> liaison chiffrée, code à 6 chiffres obligatoire. Rien n&#39;est affiché ni exécuté avant la saisie du bon code. Après 5 échecs, le Bluetooth est bloqué 15 minutes.</li>
<li><strong>SMS :</strong> renseigner <code>SMS_ALLOWED_NUMBER</code>. Sinon, toute personne connaissant le numéro de la SIM peut demander la position. Un numéro d&#39;expéditeur peut être falsifié : c&#39;est un filtre, pas une garantie.</li>
<li><strong>HTTPS :</strong> les données sont chiffrées, mais le certificat du serveur n&#39;est pas vérifié. Une personne capable de détourner la connexion pourrait se faire passer pour le serveur.</li>
<li><strong>USB :</strong> aucun mot de passe. Qui a accès au port USB a accès à tout, y compris aux identifiants enregistrés dans l&#39;ESP32.</li>
</ul>
<h2>Dépannage</h2>
<table>
<thead>
<tr>
<th>Message ou symptôme</th>
<th>Que faire</th>
</tr>
</thead>
<tbody>
<tr>
<td><code>Sketch too big</code></td>
<td>Choisir la partition « Huge APP »</td>
</tr>
<tr>
<td><code>Aucune donnee recue du GPS</code></td>
<td>Vérifier TX du GPS → GPIO16 et l&#39;alimentation</td>
</tr>
<tr>
<td>Pas de fix</td>
<td>Placer l&#39;antenne vers le ciel ; le premier fix peut prendre plusieurs minutes</td>
</tr>
<tr>
<td><code>SIM7600 : pas de reponse</code></td>
<td>Vérifier câblage et alimentation, essayer <code>simreset</code>, brancher <code>SIM_RESET_PIN</code></td>
</tr>
<tr>
<td><code>Carte SIM : ABSENTE</code> ou <code>NON DETECTEE</code></td>
<td>Vérifier la carte, puis <code>reboot</code></td>
</tr>
<tr>
<td><code>4G : echec de la connexion de donnees</code></td>
<td>Vérifier l&#39;APN et le forfait</td>
</tr>
<tr>
<td><code>Position REFUSEE (HTTP 400)</code></td>
<td>Vérifier <code>DEVICE_ID</code> dans Traccar, <code>TRACCAR_HTTPS</code> et <code>TRACCAR_PORT</code></td>
</tr>
<tr>
<td><code>redirection du serveur, HTTP 301</code></td>
<td>Le serveur attend du HTTPS : <code>TRACCAR_HTTPS = true</code> et port 443</td>
</tr>
<tr>
<td><code>HTTPS par le WiFi : memoire insuffisante</code></td>
<td>Noter les valeurs affichées ; les envois passent par la 4G si elle est disponible</td>
</tr>
<tr>
<td>Le téléphone ne voit pas le tracker</td>
<td>Utiliser l&#39;onglet <strong>Bluetooth LE</strong> de l&#39;appli ; attendre 15 min après 5 échecs</td>
</tr>
<tr>
<td>Le téléphone se déconnecte tout de suite</td>
<td>Supprimer le tracker des réglages Bluetooth du téléphone et ressaisir le code</td>
</tr>
</tbody>
</table>
<p>Pour un diagnostic plus poussé, taper <code>debug on</code>.</p>
