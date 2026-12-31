# Wakeupino (ESP32 Wake-on-LAN)

Firmware per **ESP32** che espone un pannello web leggero per inviare pacchetti **Wake-on-LAN (WoL)**, verificare lo stato online/offline dei dispositivi tramite ping sequenziale dal browser e gestire la configurazione da interfaccia web (`setting`) con salvataggio persistente su `Preferences` (NVS)[cite: 1].

## Come funziona

- **Pannello principale (`/`, `/esp32`, `/advance`, `/advanced`)**: la pagina viene restituita subito senza bloccare il caricamento sui ping. I dispositivi con un IP configurato mostrano un pallino pulsante (`.dot.wait`) e il browser interroga `/advstatus?id=<n>` **un dispositivo alla volta**, aggiornando lo stato (acceso/spento/nessuna risposta) e ripetendo il controllo ogni 10 secondi solo quando la scheda è visibile[cite: 1].
- **Ping lato ESP32**: `PingDevice()` esegue una sessione `esp_ping` alla volta (`count = 1`, timeout configurabile da `PING_TIMEOUT_MS`), evitando ping paralleli simultanei[cite: 1].
- **Invio Magic Packet (`/action`, `/esp32/action`)**: accetta `cmd=wakeon|MAC|IP_BROADCAST` (IP opzionale; se omesso usa `WiFi.broadcastIP()`), valida il MAC, applica un cooldown anti-spam (`WAKE_COOLDOWN_MS`) e invia 3 pacchetti UDP sulla porta `9`[cite: 1].
- **Impostazioni (`/setting`)**: protetta da password (`SETTINGPASSWORD`) con rallentamento progressivo sui tentativi errati. Permette di configurare fino a 8 dispositivi (nome, MAC, IP opzionale) e i parametri di rete/log salvati in NVS: abilitazione log UDP, IP e porta del server di log, e IP del reverse proxy[cite: 1].
- **Controllo accessi e reverse proxy**: le rotte protette consentono l'accesso dalla rete locale o dall'IP del proxy configurato (`proxyIp`). Quando la richiesta proviene dal proxy, i link verso pagina, azione e stato usano i percorsi sotto `/esp32/` (e `WEBSITEBASE` per pagine/azioni)[cite: 1].
- **Wi-Fi e LED di stato**: prova prima la rete principale (`SSID`) e, solo se non riesce e `SSIDEM` non è vuota, tenta la rete di emergenza. `LED_PIN` (GPIO 2) resta **acceso solo quando l'ESP32 non è connesso al Wi-Fi** e spento quando è online; se resta offline oltre `WIFI_RESTART_MS`, riavvia la scheda[cite: 1].
- **Log**: stampa su `Serial` in inglese e, se abilitato, invia gli stessi messaggi via UDP a `logServerIp:logServerPort`[cite: 1].

## Installazione

1. **Prepara l'ambiente di sviluppo**: installa l'Arduino IDE (o PlatformIO) con il supporto per schede **ESP32** (lo sketch usa `WiFi.h`, `WiFiUdp.h`, `WebServer.h`, `Preferences.h` e `ping/ping_sock.h`)[cite: 1].
2. **Scarica il progetto**: clona e apri con arduino ide il progetto opportuno.
3. **Configura le credenziali**: **rinomina `credentials.h.example` in `credentials.h`** e compilalo con i tuoi valori reali prima di compilare:
   - `SSID` e `PASSWORDSSID` (rete Wi-Fi principale)
   - `SSIDEM` e `PASSWORDEM` (rete di emergenza; se `SSIDEM` è vuota viene ignorata)
   - `SETTINGPASSWORD` (password per accedere a `/setting`)
   - `WEBSITEBASE` (URL base pubblico usato quando la richiesta arriva dal reverse proxy, es. `https://tuodominio.it`)
4. **Compila e carica**: seleziona la scheda ESP32 e la porta seriale, quindi esegui *Upload*.
5. **Primo avvio e verifica**: apri il Serial Monitor a `9600` baud per leggere l'IP assegnato e l'elenco degli endpoint (`http://<ip-esp32>:22113/advance`, `/setting`, `/advstatus`, ecc.), poi entra in `/setting` per salvare dispositivi, IP proxy (default `192.168.1.100`) e porta/IP del server di log (default `5140`).
Setta un ip statico al esp32 tramite router e se vuoi accederci da remoto apri la porta WEB_PORT 

## Endpoint principali

| Route | Controllo IP | Descrizione |
| --- | --- | --- |
| `/`, `/esp32` | Locale o proxy | Pannello Wake-on-LAN |
| `/advance`, `/advanced` | Nessuno | Pannello Wake-on-LAN |
| `/advstatus?id=<n>` | Nessuno | Stato online (`1`) / offline (`0`) del dispositivo `n` |
| `/action` | Locale o proxy | Esegue comando WoL |
| `/esp32/action` | Nessuno | Esegue comando WoL |
| `/setting` | Locale o proxy | Login e configurazione salvata in NVS[cite: 1] |

## Advanced option

Se vuoi un dns locale con cui puoi accedere tramite nome dominio rimuovi i commenti di include MDNS e il blocco commento in /*//MDNS