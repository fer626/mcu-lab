# Protocolo OTA v2 (ESP-NOW, `mcu-lab` ↔ nodos C3)

Fuente única de verdad para A2–A5. Implementación pura en `main/protocol_ota.c`;
modelo de estado de `main/ota_receiver.c` y `main/ota_gateway.c` delega en ella.

## 1. Formato de trama

Todas las tramas usan una única cabecera fija de **32 bytes** (little-endian) y
un bloque criptográfico común. Tamaño máximo en el aire: `32 + 12 + 160 + 16 =
220` bytes ≤ `ESP_NOW_MAX_DATA_LEN (250)`.

| Campo | Bytes | Significado |
|---|---|---|
| `magic` | 1 | `'N'` (0x4E) |
| `type` | 1 | `1 HELLO`, `2 REPLY`, `3 OTA_BEGIN`, `4 OTA_CHUNK`, `5 OTA_END`, `6 OTA_ACK`, `7 OTA_NACK`, `8 OTA_STATUS` |
| `proto_ver` | 1 | `2` |
| `flags` | 1 | bit 0 = GCM cifrado (`HELLO` va en claro, resto cifrado) |
| `session_id` | 8 | `SHA256(sha256_app[32] || fw_version[16])[:8]` |
| `seq` | 4 | contador monotónico por emisor, persistido en NVS |
| `target_ids` | 4 | bitmask: bit0 hub, bit1 tinaco, bit2 bomba, bit3 cisterna |
| `offset` | 4 | byte offset en `app.bin` (`CHUNK`, `ACK`, `NACK`) |
| `len` | 2 | bytes útiles de payload (`0..160`) |
| `crc32` | 4 | CRC32 IEEE del payload en claro |
| `status` | 1 | código de estado (`ACK`/`NACK`/`STATUS`) |
| `reserved` | 1 | `0` |

Trama completa: `hdr[32] || nonce[12] || ct[len] || tag[16]`. Para `HELLO`:
`hdr[32] || texto` (flags=0, sin nonce/tag), compatible con la demo actual.

`nonce[12] = src(1) || seq(4) || azar(7)`. **AAD = los 32 bytes de cabecera**
completos; GCM autentica además el payload cifrado. Así no se puede alterar
`type`, `seq`, `offset`, `len`, `crc32`, `target_ids` ni `session_id`.

Código de estado (`status`):
`0 OK`, `1 BAD_SESSION`, `2 BAD_OFFSET`, `3 BAD_CRC`, `4 BAD_TARGET`,
`5 BAD_SHA256`, `6 TOO_LARGE`, `7 BUSY`, `8 ROLLBACK_DETECTED`, `9 NO_PARTITION`.

## 2. Payload de `OTA_BEGIN` y `OTA_END` (`ota_meta_t`, 52 bytes)

```
uint32_t total_len;      /* bytes de app.bin */
uint8_t  sha256[32];     /* SHA256 de app.bin completo */
char     fw_version[16]; /* version UTF-8, rellena de NUL */
```

`len = 52`, `crc32 = CRC32(meta)`. El nodo recalcula `session_id` a partir de
`(sha256, fw_version)` y lo compara con la cabecera: un `session_id` ajeno se
rechaza con `BAD_SESSION`.

## 3. Flujo y máquina de estados

```
hub (gateway)                          C3 (receptor)
OTA_BEGIN(meta, session, target_ids) ->  valida session/target/total_len
                                     <- OTA_ACK(offset=0 o offset reanudado)
OTA_CHUNK(offset, len, crc32, ct)   ->  valida offset/crc32/len
                                     <- OTA_ACK(offset=offset+len) | OTA_NACK
...                                 ...
OTA_END(meta)                       ->  valida offset==total_len y SHA256
                                     <- OTA_ACK(OK); esp_ota_set_boot_partition; reboot
```

Estados del receptor: `IDLE`, `RECEIVING`, `COMMITTING`, `BOOT_TEST`.

- **Idempotencia de `OTA_BEGIN`:** si llega el mismo `session_id` mientras se
  está en `RECEIVING`, responde `OTA_ACK` con el `offset` ya confirmado para
  reanudar; no reinicia la escritura.
- **Idempotencia de `OTA_CHUNK`:**
  - `offset == state.offset` y CRC válido ⇒ escribe, `state.offset += len`,
    responde `OTA_ACK(offset)`.
  - `offset + len <= state.offset` y CRC válido ⇒ duplicado ya escrito: no
    escribe, responde `OTA_ACK(state.offset)`.
  - `offset > state.offset` o solapamiento parcial ⇒ `OTA_NACK(BAD_OFFSET,
    offset=state.offset)` para que el gateway reanude desde ahí.
  - `CRC32` inválido ⇒ `OTA_NACK(BAD_CRC, offset=state.offset)`.
- **`OTA_END`:** exige `state.offset == total_len`, meta idéntica a `BEGIN` y
  `SHA256` acumulado igual al declarado; si no ⇒ `OTA_NACK(BAD_SHA256)`.
  Al aceptar, pasa a `COMMITTING`, marca la partición de arranque y sella su
  ACK final (`restart_pending`); el handler NUNCA reinicia: el llamador
  transmite el ACK por radio, espera 500 ms y recién entonces reinicia en la
  imagen nueva. Si el gateway pierde ese ACK final (el nodo ya reinició), no
  asume éxito: espera a que el nodo responda su siguiente `hola` autenticado
  (hasta 40 s) antes de confirmar la transferencia.
- **Anti-replay:** `seq` del emisor debe ser estrictamente mayor que el último
  `seq` aceptado para ese `session_id`; se persiste en NVS.
- **Persistencia:** `ota_session`, `ota_offset`, `ota_sha256`, `ota_state`,
  `fw_version`, `device_id`, `role`, `name` y `seq` viven en NVS (`nvs` se
  conserva entre OTA por `partitions_ota.csv`).

## 4. Rollback (A5)

`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` ya está activo desde `v0.2.0`. Tras
`OTA_END` y reboot, la nueva imagen debe completar auto-test (NVS, radio y
consola) y llamar `esp_ota_mark_app_valid_cancel_rollback`. Si no lo hace,
bootloader vuelve a la ranura anterior conservando NVS; el estado persistido
`BOOT_TEST` permite informar `ROLLBACK_DETECTED` al gateway en el siguiente
`OTA_STATUS`.
