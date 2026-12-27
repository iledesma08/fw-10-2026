#include "cmd_handler.h"
#include "adc.h"
#include "cmd_protocol_defs.h"
#include "dma.h"
#include "frame_parser.h"
#include "includes.h"
#include "led.h"
#include "strutils.h"
#include <stddef.h>

/* Bytes del arreglo / tamano de un elemento */
#define CMD_TABLE_LEN (sizeof(cmd_table) / sizeof(cmd_table[0]))

typedef uint8_t (*cmd_handler_t)(const uint8_t *payload, uint16_t payload_len,
                                 uint8_t *resp_data, uint16_t *resp_len);

typedef struct {
  uint8_t opcode;
  cmd_handler_t handler;
} cmd_entry_t;

/* ==================== Helpers little-endian ==================== */

static uint16_t read_u16_le(const uint8_t *p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_u32_le(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

static void write_u32_le(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
  p[2] = (uint8_t)((v >> 16) & 0xFFu);
  p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* ==================== Validacion de direcciones ==================== */

static int in_region(uint32_t addr, uint32_t n_words, uint32_t start,
                     uint32_t size) {
  if (n_words == 0 || (addr & 3u) != 0) {
    return 0;
  }
  if (addr < start || addr >= start + size) {
    return 0;
  }
  return n_words <= (((start + size) - addr) >> 2);
}

static int addr_range_valid(uint32_t addr, uint32_t n_words) {
  return in_region(addr, n_words, ADDR_START_INST, ADDR_SIZE_INST) ||
         in_region(addr, n_words, ADDR_START_DATA, ADDR_SIZE_DATA) ||
         in_region(addr, n_words, ADDR_START_REG_FILE, ADDR_SIZE_REG_FILE);
}

/* Llamar solo DESPUES de confirmar addr_range_valid(addr, n_words) */
static int range_hits_reset(uint32_t addr, uint32_t n_words) {
  uint32_t rst = (uint32_t)(uintptr_t)&REG_MCU_RESET;
  uint32_t last = addr + ((n_words - 1u) << 2);
  return (rst >= addr && rst <= last);
}

/* ==================== Handlers de comandos ==================== */

static uint8_t cmd_adc(const uint8_t *payload, uint16_t payload_len,
                       uint8_t *resp_data, uint16_t *resp_len) {
  return STATUS_ERROR_UNKNOWN_OPCODE;
}

static uint8_t cmd_dma(const uint8_t *payload, uint16_t payload_len,
                       uint8_t *resp_data, uint16_t *resp_len) {
  return STATUS_ERROR_UNKNOWN_OPCODE;
}

static uint8_t cmd_mem_read(const uint8_t *payload, uint16_t payload_len,
                            uint8_t *resp_data, uint16_t *resp_len) {
  return STATUS_ERROR_UNKNOWN_OPCODE;
}

static uint8_t cmd_mem_write(const uint8_t *payload, uint16_t payload_len,
                             uint8_t *resp_data, uint16_t *resp_len) {
  return STATUS_ERROR_UNKNOWN_OPCODE;
}

static uint8_t cmd_led(const uint8_t *payload, uint16_t payload_len,
                       uint8_t *resp_data, uint16_t *resp_len) {
  if (payload_len < 1) {
    return STATUS_ERROR_LENGTH;
  }

  uint8_t led_op = payload[0];

  if (led_op == LED_OP_GET) {
    if (payload_len != 1) {
      return STATUS_ERROR_LENGTH;
    }
    resp_data[0] = (uint8_t)led_get_mask();
    *resp_len = 1;
    return STATUS_OK;
  }

  if (led_op == LED_OP_SET) {
    if (payload_len != 2) {
      return STATUS_ERROR_LENGTH;
    }
    led_write(payload[1]);
    return STATUS_OK;
  }

  return STATUS_ERROR_INVALID_PARAM;
}

/* ==================== Tabla y despacho ==================== */

static const cmd_entry_t cmd_table[] = {
    {OP_ADC, cmd_adc},           {OP_DMA, cmd_dma},
    {OP_MEM_READ, cmd_mem_read}, {OP_MEM_WRITE, cmd_mem_write},
    {OP_LED, cmd_led},
};

static cmd_handler_t find_cmd(uint8_t op) {
  for (size_t i = 0; i < CMD_TABLE_LEN; i++) {
    if (cmd_table[i].opcode == op) {
      return cmd_table[i].handler;
    }
  }
  return NULL;
}

void cmd_process_frame(const uint8_t *body, uint16_t len,
                       const uint8_t footer[2]) {
  uint8_t crc_check = str_crc8(body, len - 1);
  uint8_t crc_received = body[len - 1];
  uint8_t op = body[0]; /* En este punto ya esta el opcode real */

  if (crc_check != crc_received) {
    send_status_only(op, STATUS_ERROR_CRC);
    return;
  }

  if (footer[0] != PKT_FOOTER_0 || footer[1] != PKT_FOOTER_1) {
    send_status_only(op, STATUS_ERROR_LENGTH); /* op = 0 solamente cuando falla
                                                  LENGTH antes de leer OPCODE */
    return;
  }

  const uint8_t *payload = &body[1];
  uint16_t payload_len = len - 2; /* 1030 max asi que uint16_t */

  cmd_handler_t handler = find_cmd(op);
  if (!handler) {
    send_status_only(op, STATUS_ERROR_UNKNOWN_OPCODE);
    return;
  }

  static uint8_t resp_data[1024]; /* static -> .bss, no carga el stack */
  uint16_t resp_len = 0;
  uint8_t status = handler(payload, payload_len, resp_data, &resp_len);
  send_response(op, status, resp_data, (status == STATUS_OK) ? resp_len : 0);
}
