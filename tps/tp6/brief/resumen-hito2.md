# TP6 — Hito 2: Guía rápida y visual

> **Idea central:** Son **3 piezas independientes**:
> 1. **Receptor:** junta bytes hasta armar una trama (o descartarla).
> 2. **Validador + Despachador:** frena con RTS, chequea integridad y elige el comando.
> 3. **Handlers + `range_valid()`:** 5 funciones cortitas sobre los drivers existentes.

---

## 1. Diagramas

| # | Archivo | Qué responde |
|---|---|---|
| 1 | [tp6-hito2-fsm-recepcion.html](tp6-hito2-fsm-recepcion.html) | Estados de lectura byte a byte (`WAIT_HDR_0` → `READ_FOOTER` → `Procesar`) |
| 2 | [tp6-hito2-a5-en-payload.html](tp6-hito2-a5-en-payload.html) | Qué hacer si aparece `0xA5` adentro de una trama (`prev_was_a5`) |
| 3 | [tp6-hito2-flujo-procesador.html](tp6-hito2-flujo-procesador.html) | Orden de verificaciones, códigos de error y ejecución |
| 4 | [tp6-hito2-rts-pegadas.html](tp6-hito2-rts-pegadas.html) | Timing de `RTS=0/1` cuando llegan dos `Memory Write` de 1038 B pegados |

---

## 2. Formato de trama (todo en **little-endian**)

**Request**

```text
 ┌──────────┬─────────┬────────┬──────────────┬───────┬──────────┐
 │  HEADER  │ LENGTH  │ OPCODE │   PAYLOAD    │  CRC  │  FOOTER  │
 │ 2 bytes  │ 2 bytes │ 1 byte │   N bytes    │1 byte │ 2 bytes  │
 │  A5 5A   │ 2..1032 │ 01..05 │ ver tabla §3 │ CRC-8 │  C3 3C   │
 └──────────┴─────────┴────────┴──────────────┴───────┴──────────┘
```

**Response**

```text
 ┌──────────┬─────────┬───────────┬────────┬────────────┬───────┬──────────┐
 │  HEADER  │ LENGTH  │ OP | 0x80 │ STATUS │    DATA    │  CRC  │  FOOTER  │
 │ 2 bytes  │ 2 bytes │  1 byte   │ 1 byte │  D bytes   │1 byte │ 2 bytes  │
 │  A5 5A   │  3 + D  │  81..85   │ 00..05 │ solo si OK │ CRC-8 │  C3 3C   │
 └──────────┴─────────┴───────────┴────────┴────────────┴───────┴──────────┘
```

- **`LENGTH`:** cantidad de bytes desde `OPCODE` hasta `CRC` inclusive (`OPCODE + PAYLOAD + CRC`). En request válido: **2 a 1032**.
- **`CRC`:** se calcula solo sobre `OPCODE + PAYLOAD` (sin `HEADER`, `LENGTH` ni `FOOTER`), usando **`str_crc8(body, body_len)`** de `fw/lib/inc/strutils.h` (poly `0x07`, init `0xFF`). No reescribirlo.
- **Test rápido:** `str_crc8({0x01, 0x02, 0x03, 0x04}, 4) == 0x32`.
- **Si `STATUS != 0x00`:** no van datos extra (`D = 0`, así que `LENGTH = 3`).

---

## 3. Comandos

| OP | Comando | Payload Request | `payload_len` válido | Datos Response (si OK) | Driver / acceso |
|---|---|---|---|---|---|
| `0x01` | **ADC** | `clk_div`(4) + `mode`(1) + `num_samples`(2) | **7** | `num_samples × 4` B | `adc_init()` + `adc_read()` *(single-shot: `mode & 1 == 0`, `1..256`)* |
| `0x02` | **DMA** | `src`(4) + `dst`(4) + `size_words`(4) | **12** | *(ninguno)* | `dma_copy()` *(`size_words >= 1`)* |
| `0x03` | **MEM_READ** | `addr`(4) + `length_words`(2) | **6** | `length_words × 4` B | `volatile uint32_t *` *(`1..256`)* |
| `0x04` | **MEM_WRITE** | `addr`(4) + `length_words`(2) + `data`(`n*4`) | **`6 + n*4`** | *(ninguno)* | `volatile uint32_t *` *(`1..256`)* |
| `0x05` | **LED** | `op`(1) + `val`(1 si `SET`) | **1** (`GET`) / **2** (`SET`) | `1 B` (`GET`) / nada (`SET`) | `led_get_mask()` / `led_write()` |

> **Nota ADC:** en el protocolo `mode` bit **0** = circular (opcional/bonus). En `adc.c` / `adc.sv`, `i_start[0]` es *start* e `i_start[1]` es *circular*. Para el obligatorio (single-shot) alcanza con llamar `adc_read()`.

---

## 4. Códigos de `STATUS`

| Código | Nombre | Cuándo se manda |
|---|---|---|
| `0x00` | `OK` | Todo salió bien |
| `0x01` | `ERROR_CRC` | CRC mal (**si fallan CRC y FOOTER a la vez, gana este**) |
| `0x02` | `ERROR_LENGTH` | `LEN` fuera de `2..1032` (`OP=0x00` → `0x80`), `FOOTER != C3 3C`, payload de tamaño incorrecto, o trama cortada por otro `A5 5A` |
| `0x03` | `ERROR_UNKNOWN_OPCODE` | `OP` fuera de `0x01..0x05` |
| `0x04` | `ERROR_INVALID_PARAM` | `num_samples`/`length_words` fuera de `1..256`, `size_words==0`, `op` de LED inválido, dirección desalineada, fuera de región, cruce de región o escritura en `REG_MCU_RESET` |
| `0x05` | `ERROR_HW` | Falla de periférico en ejecución |

---

## 5. Situaciones

### A. Ruido vs. error vs. silencio
| Situación | ¿Responde? | Qué hace |
|---|---|---|
| Bytes sueltos antes de `A5 5A` | **NO** | Se ignoran |
| `0xA5` seguido de `!= 0x5A` (buscando header) | **NO** | Si es `0xA5`, seguir esperando `0x5A`; si no, volver a `WAIT_HDR_0` |
| Silencio `> SILENCE_CLOCKS` en trama a medias | **NO** | Descartar y volver a `WAIT_HDR_0` |
| `A5 5A` en medio de `READ_LEN/BODY/FOOTER` | **SÍ** | `ERROR_LENGTH` (`OP` o `0x00` si no llegó) + saltar a `READ_LEN` |
| `LEN < 2` o `LEN > 1032` | **SÍ** | `ERROR_LENGTH` con `OP_RESP = 0x80` |
| `CRC` mal y/o `FOOTER` mal | **SÍ** | `ERROR_CRC` tiene prioridad sobre `ERROR_LENGTH`; **no ejecutar** |

- **Timeout de silencio:** `clock_cycles()` / `clock_elapsed(last_rx)` de `fw/lib/inc/clock.h`.
  - Actualizar `last_rx = clock_cycles()` **cuando llega un byte** (no al empezar a esperar).
  - Elegir `SILENCE_CLOCKS` entre `2000` y `150000` (ej. `40000u`).
  - Solo chequear silencio cuando **hay una trama a medias**.

### B. Control de flujo RTS
- Arrancar `main()` con `uart1_set_rts(1)`.
- Bajar `uart1_set_rts(0)` **antes** de verificar el CRC de una trama larga, ejecutar un comando o mandar la respuesta.
- Después de bajar `RTS` todavía pueden llegar hasta **3 bytes** (1 en curso + `skid = 2`): el FIFO RX tiene 16 B, así que no conviene dejar que se acumule antes de bajarlo.
- Al terminar de responder y volver a leer, subir `uart1_set_rts(1)`.

### C. Seguridad de bus (si falla esto, el PicoRV32 se cuelga para siempre)
Regiones válidas (usar macros de `fw/config.h`, **nunca hardcodear**):
- `INST`: `[ADDR_START_INST, ADDR_START_INST + ADDR_SIZE_INST)` → `0x0000_0000..0x0001_FFFF`
- `DATA`: `[ADDR_START_DATA, ADDR_START_DATA + ADDR_SIZE_DATA)` → `0x0002_0000..0x0003_FFFF`
- `REG_FILE`: `[ADDR_START_REG_FILE, ADDR_START_REG_FILE + ADDR_SIZE_REG_FILE)` → `0x0004_0000..0x0005_FFFF`

Checklist para `MEM_READ`, `MEM_WRITE`, `DMA`:
- [ ] `addr % 4 == 0` (alineado a palabra; en `DMA`, tanto `src` como `dst`)
- [ ] Sin overflow en `n_words * 4` (`n_words <= (region_end - addr) >> 2`)
- [ ] Todo el rango cabe en **una sola** de las 3 regiones (**no cruzar** de `INST` a `DATA` ni de `DATA` a `REG_FILE`)
- [ ] **No reutilizar `dma_range_valid()` de `dma.c` tal cual** (deja pasar cruces de región)
- [ ] En **`MEM_WRITE`**: el rango **no toca `(uint32_t)&REG_MCU_RESET` (`0x40014`)**

### D. Diseño
La consigna (§5) evalúa **qué patrón de diseño de la teoría se aplicó y por qué** (problema concreto, alternativas descartadas y costo). Combinaciones que se me ocurren para este TP:
- **FSM** para la sincronización/recepción byte a byte (en vez de flags sueltos).
- **Tabla de despacho con punteros a función (Callback / Command table)** para mapear `OPCODE → handler` (permite que agregar un comando nuevo no toca el parser).
- **Queuing / control de flujo** (ya aplicado en el hito 1 con RTS).

---

## 6. Plan de implementación paso a paso

1. [ ] **Esqueleto + `LED`:** FSM básica + `send_resp()` + `LED SET/GET` → probar con un `.txt` mínimo (`UART1_SCRIPT=...`).
2. [ ] **Errores de trama:** `CRC`, `FOOTER`, `LEN` fuera de rango, `OP` desconocido, prioridad `CRC > FOOTER`.
3. [ ] **Resincronización:** `prev_was_a5` (`A5 5A` en trama + `A5` sueltos en payload) + `SILENCE_CLOCKS`.
4. [ ] **`range_valid()` + `MEM_READ`/`MEM_WRITE`:** incluye test de cruce de región y `REG_MCU_RESET`.
5. [ ] **`DMA` y `ADC`:** chequeo de `src`/`dst` en una sola región + single-shot `1..256`.
6. [ ] **RTS en tramos bloqueantes:** correr `make test_main` completo y verificar `expect_no_overrun`.
7. [ ] **Tests propios:** sumar casos en `fw/tests/` (bordes de región, `A5 A5 5A`, etc.) y documentar los patrones en el informe.

---

## 7. Cómo leer y armar un patrón de test (`.txt`)

Los patrones se guardan en `fw/tests/<nombre>.txt` y describen qué manda el host por UART1 y qué respuesta espera del firmware.

### Cabecera mínima

```text
baud 32             # clocks por bit (igual a UART1_SIM_BAUD_DIV)
gap 0               # clocks extra de idle entre bytes
skid 2              # bytes que el host igual manda tras ver RTS=0
timeout 2000000     # espera max. por cada '<' o RTS (alto por el CRC del bootloader)
```

### Directivas (cómo leer cada línea)

| Línea | Qué hace |
|---|---|
| `> A5 5A ...` | Envía esos bytes en hex (`b*N` repite `b` N veces, ej. `00*40`) |
| `>! 55` | Envía el byte con bit de stop en `0` (*framing error*) |
| `< A5 5A ...` | Espera exactamente esos bytes |
| `xx` / `xx*N` | Solo en `<`: acepta cualquier valor (útil para muestras del ADC) |
| `crc` | Solo en `<`: el testbench calcula el CRC-8 desde `OPCODE` hasta el byte anterior |
| `wait N` | Pausa de `N` clocks sin enviar nada (útil para probar silencio) |
| `drain N` | Espera `N` clocks y descarta lo recibido |
| `expect_no_overrun` | Al final: falla si la UART1 perdió algún byte en toda la prueba |

### Generar tramas con `cmdframe.py` (sin calcular `LENGTH` ni `CRC` a mano)

```bash
C="python3 fw/tools/cmdframe.py"

$C req  05 00 55                    # LED SET 0x55 (linea '>')
$C resp 85 00                       # respuesta OK (linea '<')
$C resp 81 00 00 --crc-token        # escribe 'crc' en vez del byte calculado
$C req  05 00 55 --bad-crc          # CRC alterado (prueba ERROR_CRC)
$C req  05 00 55 --bad-footer       # FOOTER alterado (prueba ERROR_LENGTH)
$C req  05 00 55 --len-delta 3      # LENGTH +3 -> trama incompleta (probar con wait 150000)
```

*(Los campos multi-byte van siempre en **little-endian**. Para payloads variables como el ADC se reemplazan los bytes de datos por `xx*N` y se deja `crc`.)*

### Cómo correrlo

```bash
make test_main UART1_SCRIPT=fw/tests/<nombre>.txt
make test_main UART1_SCRIPT=fw/tests/<nombre>.txt VERBOSE=1       # imprime cada byte
make test_main UART1_SCRIPT=fw/tests/<nombre>.txt MAX_CYCLES=30000000
```

> **Cuidado con `run_test.sh`:** si la ruta de `UART1_SCRIPT` no existe, el script **no da error** y omite `+UART1_SCRIPT`, dejando al firmware girando hasta `MAX_CYCLES` esperando bytes. Conviene verificar que el archivo exista antes de correr el comando.
