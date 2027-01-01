# mcu-lab

[English](#english) · [Español](#español)

---

## English

A minimal ESP-IDF starter with **ESP-NOW authenticated encryption**: the
ESP32-S3 hub shows on a 128x64 OLED the nodes that answer, but only if the
message passes an AES-128-GCM tag check and a sequence-number check.

### What it does

- Prints chip info and MAC address on boot.
- S3 hub: broadcasts a public `hola` every 30 s (trigger only, no secret) and
  renders on the OLED **GSM-style Wi-Fi signal bars** (3 filled = excellent,
  2 = stable, 1 = weak but connected, outline = no connection) plus the name +
  message of each node that answers **with a valid tag**. The display also
  self-heals without reads (the SSD1306 I2C read path is optional and most
  cheap modules skip it): the hub probes the panel presence by ACK on a
  10-second period and sends an invisible heartbeat — re-setup without
  ever switching the display off plus a redraw of the same content — so a
  cut power rail, even reconnected faster than a probe, leaves the panel
  dark for at most one period with no visible blink and no reboot.
- C3 node: replies `"Hola mundo, Neko"` encrypted with a key derived from the
  shared seed and its own MAC, with `src`, `dst`, `seq` and the header as AAD.
- Replay is rejected: a repeated `seq` is dropped before decryption.
- OTA v2 over ESP-NOW: the S3 gateway streams `manifest.json` + `app.bin` from
  `neko-cli ota serve` and pushes authenticated 220-byte chunks to the C3; the
  OLED shows a progress bar, and the bootloader rolls back automatically if the
  new image fails its self-test. See [`docs/OTA-PROTOCOL.md`](docs/OTA-PROTOCOL.md).
- Builds one firmware per target from a single source tree via GitHub Actions.

### Security model

| Layer | Mechanism | State in this demo |
|-------|-----------|--------------------|
| App | AES-128-GCM, 16-byte tag, AAD over header, nonce `src+seq+random` | Always on |
| Key derivation | `HKDF-SHA256(DEVICE_SEED, salt=MAC, info="nk/1")` → 16 bytes | Every board derives its own key from the same seed |
| Replay | `seq` per node, stored in NVS on the C3 | Always on |

The test node replies to **any hub MAC** it hears, so you do not need to know
MAC addresses to try it. Anyone can hear the public `hola`, but nobody without
the seed can forge a reply or read the payload. Adding a board needs no new
secret or MAC list: flash it with the same seed.

### Key material (important)

- `main/secrets.h` is **gitignored** and holds the real seed.
- If it is missing (e.g. in CI), `main/secrets_dev.h` is used: it has a fixed,
  **public** seed (`00..1f`) — good only to check that the build works, not for
  privacy.
- To get private binaries, add **one GitHub repository secret** (Settings →
  Secrets → Actions): `DEVICE_SEED`, **64 hex characters** = 32 random bytes
  (`python3 -c "import secrets; print(secrets.token_hex(32))"`). CI rejects
  anything that is not 64 hex chars and marks `profile=prod` only when valid.
- Rotating the seed means flashing every board again.

### Master/slave architecture (executable contract)

- **Master (S3)**: the only board with LAN connectivity — Wi-Fi
  credentials, network interface, AP scan and the HTTP→ESP-NOW OTA
  gateway live exclusively in its code section.
- **Slaves (C3)**: ESP-NOW is the mandatory core; the Wi-Fi *radio*
  driver initialises because ESP-NOW rides on 802.11, but a slave can
  never associate (no connect, no netif, no credentials, no scan).
  `tests/test_architecture.py` fails the build if any of that ever
  reaches the node section.
- **Optional slave capabilities** (OLED, BLE) are build profiles
  (`CONFIG_NEKO_SLAVE_OLED`, `CONFIG_NEKO_SLAVE_BLE`, off by default).
  For maintenance, the master pushes a debug variant over FOTA and
  returns the lean one afterwards — no cable, and production slaves
  never carry drivers their purpose doesn't need.

- **Multi-master**: the architecture tolerates N masters out of the box —
  nodes reply to whichever hub triggered them (`pkt.src`), and each node's
  key derives from its own MAC + the shared seed, so any master
  authenticates any node (pinned by `tests/test_architecture.py`). With
  2 masters and 3 nodes the data plane is ~8 tiny frames per 30-second
  cycle — negligible airtime. Keep OTA one-master-at-a-time as an
  administrative rule: concurrent streams of the same image stay safe
  (offset-idempotent chunks, unicast ACKs, END-as-committed) but double
  the airtime.

### Wiring (OLED on the ESP32-S3)

| OLED | ESP32-S3-DevKitC-1 |
|------|--------------------|
| VCC  | 3V3                |
| GND  | GND                |
| SDA  | GPIO8              |
| SCL  | GPIO9              |

Address `0x3C`. Pins, channel and power live in [`main/board.h`](main/board.h).
`TX_POWER_QDBM=34` (8.5 dBm) is for the bench; use `TX_POWER_QDBM_ROOF=78`
(20 dBm) for the roof tinaco.

### Verifying

The S3 (hub) and C3 (node) consoles use the built-in USB Serial/JTAG as their
primary console (`sdkconfig.defaults`, `sdkconfig.defaults.esp32c3`), so logs
and the `s3> ` / `c3> ` REPL share the USB cable used for flashing. No UART
bridge or baud-rate setting is needed. The Wi-Fi driver logs are quieted to
WARN so the console stays readable; type `ver` on either board for a compact
identity block (firmware, running slot, Wi-Fi state) at any time.

1. Flash `out-a` (S3) and `out-b` (C3) from the Actions artifacts.
2. On the S3 console you should see `AUTH OK <- c3-XXXX ...`; the OLED shows
   `c3-XXXX` / `Hola mundo, Neko`.
3. Change one byte of `DEVICE_SEED` in the hub and rebuild: you get `AUTH FAILED`
   and the OLED stays empty.
4. Replay an old frame: `replay seq=... (last=...)` is logged and discarded.
5. A sniffer sees only random bytes for the reply (the `hola` is public).

### Layout

```
main/
├── board.h         # pins, channel, power
├── main.c          # hub (S3) + node (C3)
├── ssd1306.c/.h    # minimal OLED driver + 5x7 font
├── protocol.h      # secure message structs
├── crypto.c/.h     # AES-128-GCM seal/open
├── device_key.c/.h # HKDF-SHA256 key derivation from seed + MAC
├── protocol_ota.c/.h  # pure C11 OTA v2 framing, CRC32, SHA-256, decisions
├── ota_crypto.c/.h    # AES-128-GCM seal/open for OTA frames
├── ota_receiver.c/.h  # C3 OTA receiver, NVS progress, auto-test
├── ota_gateway.c/.h   # S3 HTTP LAN -> ESP-NOW gateway, ACK/NACK resume
├── secrets.h       # REAL DEVICE_SEED - gitignored
└── secrets_dev.h   # public dev seed (CI fallback)
```

### License

MIT. See [LICENSE](LICENSE).

---

## Español

Plantilla ESP-IDF con **cifrado autenticado ESP-NOW**: el hub S3 muestra en una
OLED de 128x64 los nodos que responden, pero solo si el mensaje pasa la firma
AES-128-GCM y la comprobación de secuencia.

### Qué hace

- Muestra info del chip y la MAC al arrancar.
- Hub S3: difunde un `hola` público cada 30 s (solo disparador) y muestra en la
  OLED **barritas de señal Wi-Fi estilo GSM** (3 llenas = excelente, 2 =
  estable, 1 = mala pero conectada, con contorno = sin conexión) y debajo el nombre
  + mensaje de cada nodo que responde **con tag válido**. La pantalla además
  se auto-cura sin lecturas (el modo read I2C del SSD1306 es opcional y la
  mayoría de los módulos económicos no lo implementan): el hub sondea la
  presencia del panel por ACK en un período de 10 segundos y envía un
  latido invisible — re-setup sin apagar jamás el display más el redibujo
  del mismo contenido — así un rail cortado, incluso reconectado más
  rápido que un sondeo, deja el panel oscuro a lo sumo un período, sin
  parpadeo visible ni reinicio.
- Nodo C3: responde `"Hola mundo, Neko"` cifrado con una clave derivada de la
  semilla compartida y su propia MAC, con `src`, `dst`, `seq` y la cabecera
  como AAD.
- Los repetidos se descartan: un `seq` ya visto se ignora antes de descifrar.
- OTA v2 por ESP-NOW: el gateway S3 descarga `manifest.json` + `app.bin` de
  `neko-cli ota serve` y envía chunks autenticados de 220 B al C3; la OLED
  muestra la barra de progreso y el bootloader hace rollback si la imagen nueva
  no pasa el auto-test. Ver [`docs/OTA-PROTOCOL.md`](docs/OTA-PROTOCOL.md).
- Compila un firmware por target desde un único árbol con GitHub Actions.

### Modelo de seguridad

| Capa | Mecanismo | Estado en este demo |
|------|-----------|---------------------|
| App | AES-128-GCM, tag de 16 B, AAD sobre cabecera, nonce `src+seq+azar` | Siempre activo |
| Derivación | `HKDF-SHA256(DEVICE_SEED, salt=MAC, info="nk/1")` → 16 B | Cada placa deriva su clave de la misma semilla |
| Replay | `seq` por nodo, guardado en NVS en el C3 | Siempre activo |

El nodo de prueba responde a **cualquier MAC de hub** que escuche, así que no
necesitas saber las MACs para probarlo. Cualquiera puede oír el `hola`, pero
sin la semilla nadie puede falsificar una respuesta ni leer el contenido.
Añadir una placa no requiere nuevos secretos ni listas de MACs: se flashea con
la misma semilla.

### Material de clave (importante)

- `main/secrets.h` está **en .gitignore** y contiene la semilla real.
- Si falta (por ejemplo en CI), se usa `main/secrets_dev.h`: una semilla fija y
  **pública** (`00..1f`), solo para comprobar que compila, no para privacidad.
- Para obtener binarios privados, añade **un único Secret del repositorio**
  (Settings → Secrets → Actions): `DEVICE_SEED`, **64 caracteres hex** = 32 bytes
  aleatorios (`python3 -c "import secrets; print(secrets.token_hex(32))"`). CI
  rechaza cualquier otro valor y solo marca `profile=prod` si es válido.
- Rotar la semilla implica reflashear todas las placas.

### Arquitectura maestro/esclavo (contrato ejecutable)

- **Maestro (S3)**: la única placa con conectividad LAN — credenciales
  Wi-Fi, interfaz de red, escaneo de APs y el gateway HTTP→ESP-NOW viven
  exclusivamente en su sección de código.
- **Esclavos (C3)**: ESP-NOW es el núcleo obligatorio; el *driver de
  radio* se inicializa porque ESP-NOW viaja sobre 802.11, pero un
  esclavo jamás puede asociarse (sin connect, sin netif, sin
  credenciales, sin escaneo). `tests/test_architecture.py` rompe el
  build si algo de eso llega algún día a la sección del nodo.
- **Capacidades opcionales del esclavo** (OLED, BLE) son perfiles de
  build (`CONFIG_NEKO_SLAVE_OLED`, `CONFIG_NEKO_SLAVE_BLE`, apagadas
  por defecto). Para mantenimiento, el maestro empuja la variante de
  debug por FOTA y devuelve la ligera al terminar — sin cable, y los
  esclavos de producción nunca llevan drivers que su propósito no pide.

- **Multi-maestro**: la arquitectura tolera N maestros de fábrica — los
  nodos responden a quien los disparó (`pkt.src`) y la clave de cada nodo
  se deriva de su propia MAC + la semilla compartida, así que cualquier
  maestro autentica a cualquier nodo (fijado en
  `tests/test_architecture.py`). Con 2 maestros y 3 nodos, el plano de
  datos son ~8 tramas diminutas por ciclo de 30 segundos — aire
  despreciable. La OTA se
  mantiene como regla administrativa de un maestro a la vez: dos flujos
  simultáneos de la misma imagen no corrompen (chunks idempotentes por
  offset, ACKs unicast, END-as-committed) pero duplican el aire.

### Conexión (OLED en la ESP32-S3)

| OLED | ESP32-S3-DevKitC-1 |
|------|--------------------|
| VCC  | 3V3                |
| GND  | GND                |
| SDA  | GPIO8              |
| SCL  | GPIO9              |

Dirección `0x3C`. Pines, canal y potencia en [`main/board.h`](main/board.h).
`TX_POWER_QDBM=34` (8.5 dBm) es para banco; usa `TX_POWER_QDBM_ROOF=78`
(20 dBm) para el tinaco del techo.

### Verificación

La consola del S3 (hub) y del C3 (nodo) usa USB Serial/JTAG como consola
primaria (`sdkconfig.defaults`, `sdkconfig.defaults.esp32c3`): logs y REPL
(`s3> ` / `c3> `) comparten el mismo cable USB del flasheo, sin puente UART
ni configuración de baudios. Los logs del driver Wi-Fi se bajan a WARN para
que la consola sea legible; escribe `ver` en cualquiera de las placas para
un bloque compacto de identidad (firmware, ranura activa, estado Wi-Fi).

1. Flashea `out-a` (S3) y `out-b` (C3) desde los artefactos de Actions.
2. En la consola del S3 debe aparecer `AUTH OK <- c3-XXXX ...`; la OLED muestra
   `c3-XXXX` / `Hola mundo, Neko`.
3. Cambia 1 byte de `DEVICE_SEED` en el hub y recompila: sale `AUTH FAILED` y la
   OLED se queda vacía.
4. Repite un paquete viejo: se registra `replay seq=... (last=...)` y se descarta.
5. Un sniffer solo ve bytes aleatorios en la respuesta (el `hola` es público).

### Estructura

```
main/
├── board.h         # pines, canal, potencia
├── main.c          # hub (S3) + nodo (C3)
├── ssd1306.c/.h    # driver OLED mínimo + fuente 5x7
├── protocol.h      # structs del mensaje seguro
├── crypto.c/.h     # AES-128-GCM seal/open
├── device_key.c/.h # derivación HKDF-SHA256 de clave a partir de seed + MAC
├── protocol_ota.c/.h  # protocolo OTA v2 puro C11: framing, CRC32, SHA-256
├── ota_crypto.c/.h    # sello/apertura GCM de tramas OTA
├── ota_receiver.c/.h  # receptor C3: NVS, progreso reanudable, auto-test
├── ota_gateway.c/.h   # gateway S3: HTTP LAN -> ESP-NOW, ACK/NACK
├── secrets.h       # DEVICE_SEED REAL - ignorado por git
└── secrets_dev.h   # semilla pública de desarrollo (fallback CI)
```

### OTA y releases (contrato F6)

Este firmware usa `partitions_ota.csv` (`nvs, otadata, phy_init, ota_0, ota_1`)
con rollback del bootloader habilitado; NVS se conserva entre actualizaciones.

El CI publica para cada tag `vX.Y.Z` los artefactos `out-a` (S3) y `out-b` (C3)
con `app.bin`, `bootloader.bin`, `partition-table.bin`, `merged-binary.bin`,
además de `manifest.json` v1 (con `min_cli_version`) y `SHA256SUMS`.
`scripts/make_manifest.py` genera el manifiesto verificando hashes y que la
tabla de particiones incluya `ota_0`, `ota_1` y `otadata`.

Versionado independiente del CLI (`esp32-station`): Conventional Commits desde
el último tag, política `0.x` (sin `1.0.0` hasta estabilizar en hardware).
El release se calcula en *Actions → Release* con `dry_run=true` por defecto;
solo si hay commits publicables se crea commit `chore(release)`, tag y Release.

Para iniciar una OTA desde la consola del S3 (con `neko-cli ota serve` activo
en la LAN):

```
ota http://<IP_LAN>:18080 [tinaco|bomba|cisterna]
```

Para que el hub S3 pueda descargar ese bundle necesita IP en la LAN: el
comando `wifi` asocia el S3 al AP 2.4 GHz del despliegue y guarda las
credenciales **solo en la NVS del chip** (nunca en el repo, ni en el build,
ni en ningún log del firmware):

```
wifi <ssid> <password>    # asocia y espera IP (~15 s); informa el canal
wifi                      # estado: credenciales en NVS, con/sin IP, canal
wifi clear                # borra credenciales y se desconecta
```

Tras cada arranque el hub reintenta la asociación por sí solo, y un latido
de 30 segundos re-escanea y re-elige un AP vivo del SSID si se pierde la IP
(p. ej. si el router reinició o el AP fijado murió), sin depender de eventos.
En mallas con
varios AP del mismo SSID en canales distintos, el comando escanea y **fija el
BSSID del AP que esté en el canal ESP-NOW** (guardado en NVS), porque si el
hub vaga a otro canal el enlace con los nodos se rompe. El firmware
nunca imprime el SSID, la contraseña ni el BSSID; el aviso de canal importa
porque ESP-NOW usa el canal fijado en `main/board.h`.

El build `prod` (semilla privada) se ejecuta una sola vez vía *Actions → Run
workflow → CI* con `require_prod=true` cuando esté configurado `DEVICE_SEED`.
Mientras falte o sea inválido, los artefactos se compilan con la semilla pública
`dev`.

```bash
python3 -m unittest discover -s tests -q   # validación ligera, sin ESP-IDF
bash tests/run_protocol_ota_host.sh        # test C host con vectores dorados
```

### Licencia

MIT. Ver [LICENSE](LICENSE).
