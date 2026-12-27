# mcu-lab

[English](#english) · [Español](#español)

---

## English

A minimal ESP-IDF starter with **ESP-NOW authenticated encryption**: the
ESP32-S3 hub shows on a 128x64 OLED the nodes that answer, but only if the
message passes an AES-128-GCM tag check and a sequence-number check.

### What it does

- Prints chip info and MAC address on boot.
- S3 hub: broadcasts a public `hola` every 10 s (trigger only, no secret) and
  renders on the OLED the name + message of each node that answers **with a
  valid tag**.
- C3 node: replies `"Hola mundo, Neko"` encrypted with its role key (the test
  node uses the `TINACO` key), with `src`, `dst`, `seq` and the header as AAD.
- Replay is rejected: a repeated `seq` is dropped before decryption.
- OTA v2 over ESP-NOW: the S3 gateway streams `manifest.json` + `app.bin` from
  `neko-cli ota serve` and pushes authenticated 220-byte chunks to the C3; the
  OLED shows a progress bar, and the bootloader rolls back automatically if the
  new image fails its self-test. See [`docs/OTA-PROTOCOL.md`](docs/OTA-PROTOCOL.md).
- Builds one firmware per target from a single source tree via GitHub Actions.

### Security model

| Layer | Mechanism | State in this demo |
|-------|-----------|--------------------|
| Link | ESP-NOW PMK + per-peer LMK (AES-CCM) | Auto only when the 3 MACs are filled in `secrets.h`; otherwise off (test mode) |
| App | AES-128-GCM, 16-byte tag, AAD over header, nonce `src+seq+random` | Always on |
| Replay | `seq` per node, stored in NVS on the C3 | Always on |

The test node replies to **any hub MAC** it hears, so you do not need to know
MAC addresses to try it. Anyone can hear the public `hola`, but nobody without
the right key can forge a reply or read the payload.

### Keys (important)

- `main/secrets.h` is **gitignored** and holds the real keys.
- If it is missing (e.g. in CI), `main/secrets_dev.h` is used: it has fixed,
  **public** keys — good only to check that the build works, not for privacy.
- To get real keys in the CI binaries, add these **GitHub repository secrets**
  (Settings → Secrets → Actions) and re-run the workflow:
  `ESPNOW_PMK`, `K_TINACO`, `K_CISTERNA`, `K_BOMBA`, `LMK_TINACO`,
  `LMK_CISTERNA`, `LMK_BOMBA`. Each is 32 hex characters (`python3 -c
  "import secrets; print(secrets.token_hex(16))"`).
- Rotating keys means flashing every board again.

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

1. Flash `out-a` (S3) and `out-b` (C3) from the Actions artifacts.
2. On the S3 console you should see `AUTH OK <- c3-XXXX ...`; the OLED shows
   `c3-XXXX` / `Hola mundo, Neko`.
3. Change one byte of `K_TINACO` in the hub and rebuild: you get `AUTH FAILED`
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
├── protocol_ota.c/.h  # pure C11 OTA v2 framing, CRC32, SHA-256, decisions
├── ota_crypto.c/.h    # AES-128-GCM seal/open for OTA frames
├── ota_receiver.c/.h  # C3 OTA receiver, NVS progress, auto-test
├── ota_gateway.c/.h   # S3 HTTP LAN -> ESP-NOW gateway, ACK/NACK resume
├── secrets.h       # REAL KEYS - gitignored
└── secrets_dev.h   # public dev keys (CI fallback)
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
- Hub S3: difunde un `hola` público cada 10 s (solo disparador) y muestra en la
  OLED el nombre + mensaje de cada nodo que responde **con tag válido**.
- Nodo C3: responde `"Hola mundo, Neko"` cifrado con la clave de su rol (el
  nodo de prueba usa la clave `TINACO`), con `src`, `dst`, `seq` y la cabecera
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
| Enlace | ESP-NOW PMK + LMK por par (AES-CCM) | Solo si las 3 MACs están en `secrets.h`; si no, apagado (modo prueba) |
| App | AES-128-GCM, tag de 16 B, AAD sobre cabecera, nonce `src+seq+azar` | Siempre activo |
| Replay | `seq` por nodo, guardado en NVS en el C3 | Siempre activo |

El nodo de prueba responde a **cualquier MAC de hub** que escuche, así que no
necesitas saber las MACs para probarlo. Cualquiera puede oír el `hola`, pero
sin la clave nadie puede falsificar una respuesta ni leer el contenido.

### Claves (importante)

- `main/secrets.h` está **en .gitignore** y contiene las claves reales.
- Si falta (por ejemplo en CI), se usa `main/secrets_dev.h`: claves fijas y
  **públicas**, solo para comprobar que compila, no para privacidad.
- Para que los binarios de CI tengan claves reales, añade estos ** Secrets del
  repositorio** (Settings → Secrets → Actions) y vuelve a ejecutar el workflow:
  `ESPNOW_PMK`, `K_TINACO`, `K_CISTERNA`, `K_BOMBA`, `LMK_TINACO`,
  `LMK_CISTERNA`, `LMK_BOMBA`. Cada uno son 32 caracteres hex (`python3 -c
  "import secrets; print(secrets.token_hex(16))"`).
- Rotar claves implica reflashear todas las placas.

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

1. Flashea `out-a` (S3) y `out-b` (C3) desde los artefactos de Actions.
2. En la consola del S3 debe aparecer `AUTH OK <- c3-XXXX ...`; la OLED muestra
   `c3-XXXX` / `Hola mundo, Neko`.
3. Cambia 1 byte de `K_TINACO` en el hub y recompila: sale `AUTH FAILED` y la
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
├── protocol_ota.c/.h  # protocolo OTA v2 puro C11: framing, CRC32, SHA-256
├── ota_crypto.c/.h    # sello/apertura GCM de tramas OTA
├── ota_receiver.c/.h  # receptor C3: NVS, progreso reanudable, auto-test
├── ota_gateway.c/.h   # gateway S3: HTTP LAN -> ESP-NOW, ACK/NACK
├── secrets.h       # CLAVES REALES - ignorado por git
└── secrets_dev.h   # claves públicas de desarrollo (fallback CI)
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

El build `prod` (claves privadas) se ejecuta una sola vez vía *Actions → Run
workflow → CI* con `require_prod=true` cuando estén configurados los 7 Secrets.
Mientras falte alguno, los artefactos se compilan con claves públicas `dev`.

```bash
python3 -m unittest discover -s tests -q   # validación ligera, sin ESP-IDF
bash tests/run_protocol_ota_host.sh        # test C host con vectores dorados
```

### Licencia

MIT. Ver [LICENSE](LICENSE).
