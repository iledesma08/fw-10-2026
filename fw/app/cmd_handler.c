#include "cmd_handler.h"
#include "adc.h"
#include "cmd_protocol_defs.h"
#include "config.h"
#include "dma.h"
#include "frame_parser.h"
#include "includes.h"
#include "led.h"
#include "strutils.h"
#include <stddef.h>
#include <stdint.h>

/* ==================== Helpers little-endian ==================== */

/* Leer elemento de 16 bits (concatenar 2 bytes contiguos a partir de la
 * direccion del puntero) */
static uint16_t read_u16_le(const uint8_t *p) {
  return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

/* Leer elemento de 32 bits (concatenar 4 bytes contiguos a partir de la
 * direccion del puntero) */
static uint32_t read_u32_le(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* Escribir elemento de 32 bits (se divide lo que se quiere escribir en 4
 * partes y se recorre la direccion usando un puntero) */
static void write_u32_le(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v & 0xFFu);
  p[1] = (uint8_t)((v >> 8) & 0xFFu);
  p[2] = (uint8_t)((v >> 16) & 0xFFu);
  p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* ==================== Validacion de direcciones ==================== */

static int in_region(uint32_t addr, uint32_t n_words, uint32_t start,
                     uint32_t size) {
  /* Rechazar accesos vacios y asegurar alineamiento */
  if (n_words == 0 ||
      (addr & 3u) != 0) { // Un múltiplo de 4 siempre termina en 00
    return 0;
  }
  /* Chequear que la direccion inicial este dentro de [start, start + size] */
  if (addr < start || addr >= start + size) {
    return 0;
  }
  /* 1. Cuantos bytes hay desde addr hasta el fin de la region
   * 2. Dividir por 4 para obtener cuantas palabras de 32 bits entran
   * 3. Devolver 1 si entran en la region, 0 si cruzan a otra */
  return n_words <= (((start + size) - addr) >> 2);
}

static int addr_range_valid(uint32_t addr, uint32_t n_words) {
  return in_region(addr, n_words, ADDR_START_INST, ADDR_SIZE_INST) ||
         in_region(addr, n_words, ADDR_START_DATA, ADDR_SIZE_DATA) ||
         in_region(addr, n_words, ADDR_START_REG_FILE, ADDR_SIZE_REG_FILE);
}

/* Llamar solo DESPUES de addr_range_valid que garantiza que n_words >= 1, que
 * addr es multiplo de 4 y que la suma no hace overflow */
static int range_hits_reset(uint32_t addr, uint32_t n_words) {
  uint32_t rst = (uint32_t)(uintptr_t)&REG_MCU_RESET;
  /* Direccion de la ultima palabra a escribir (idx de la ultima palabra
   * multiplicado por 4, del tamano de cada palabra en bytes) */
  uint32_t last = addr + ((n_words - 1u) << 2);
  /* Si alguna palabra pisa REG_MCU_RESET, devolver 1 (rechazar) */
  return (rst >= addr && rst <= last);
}

/* ==================== Handlers de comandos ==================== */

typedef uint8_t (*cmd_handler_t)(const uint8_t *payload, uint16_t payload_len,
                                 uint8_t *resp_data, uint16_t *resp_len);

static uint8_t cmd_adc(const uint8_t *payload, uint16_t payload_len,
                       uint8_t *resp_data, uint16_t *resp_len) {
  if (payload_len != 7) {
    return STATUS_ERROR_LENGTH;
  }

  uint32_t clk_div = read_u32_le(&payload[0]);
  uint8_t mode = payload[4];
  uint16_t num_samples = read_u16_le(&payload[5]);

  if (num_samples < 1 || num_samples > REG_ARRAY_ADC_BUFF_SIZE) {
    return STATUS_ERROR_INVALID_PARAM;
  }
  if ((mode & 1u) != 0) {
    return STATUS_ERROR_INVALID_PARAM; // TODO: solo single-shot
  }
  if (clk_div == 0) {
    return STATUS_ERROR_INVALID_PARAM;
  }

  static uint32_t
      samples[REG_ARRAY_ADC_BUFF_SIZE]; /* static -> .bss, no carga el stack */

  adc_init(clk_div);
  int samples_done = adc_read(samples, num_samples);
  if (samples_done != (int)num_samples) {
    return STATUS_ERROR_HW;
  }

  for (uint16_t i = 0; i < num_samples; i++) {
    /* Cada sample es una palabra de 32 bits*/
    write_u32_le(&resp_data[i * 4u], samples[i]);
  }

  *resp_len = (uint16_t)(num_samples * 4u);
  return STATUS_OK;
}

static uint8_t cmd_dma(const uint8_t *payload, uint16_t payload_len,
                       uint8_t *resp_data, uint16_t *resp_len) {
  (void)resp_data; // La respuesta no tiene datos

  if (payload_len != 12) {
    return STATUS_ERROR_LENGTH;
  }

  /* dma_copy espera void *dst, no const volatile uint32_t *.
   * addr_range_valid y range_hits_reset reciben uint32_t (evitar castear ida y
   * vuelta)
   * Conviene dejar src y dst como uint32_t y castear recién al llamar a
   * dma_copy() */
  uint32_t src = read_u32_le(&payload[0]);
  uint32_t dst = read_u32_le(&payload[4]);
  uint32_t size_words = read_u32_le(&payload[8]);

  if (size_words == 0 || !addr_range_valid(src, size_words) ||
      !addr_range_valid(dst, size_words) || range_hits_reset(dst, size_words)) {
    return STATUS_ERROR_INVALID_PARAM;
  }

  dma_copy((const void *)(uintptr_t)src, (void *)(uintptr_t)dst, size_words);

  *resp_len = 0; /* No hay response */
  return STATUS_OK;
}

static uint8_t cmd_mem_read(const uint8_t *payload, uint16_t payload_len,
                            uint8_t *resp_data, uint16_t *resp_len) {
  if (payload_len != 6) {
    return STATUS_ERROR_LENGTH;
  }

  uint32_t addr = read_u32_le(&payload[0]);
  uint16_t length_words = read_u16_le(&payload[4]);

  if (length_words < 1 || length_words > 256 ||
      !addr_range_valid(addr, length_words)) {
    return STATUS_ERROR_INVALID_PARAM;
  }

  /* Conversion de addr a puntero */
  /* volatile evita que GCC cachee u omita la lectura si `addr` cae en un
   * registro MMIO */
  const volatile uint32_t *src = (const volatile uint32_t *)(uintptr_t)addr;
  for (uint16_t i = 0; i < length_words; i++) {
    write_u32_le(&resp_data[i * 4u], src[i]);
  }
  *resp_len = (uint16_t)(length_words * 4u);
  return STATUS_OK;
}

static uint8_t cmd_mem_write(const uint8_t *payload, uint16_t payload_len,
                             uint8_t *resp_data, uint16_t *resp_len) {
  (void)resp_data; // La respuesta no tiene datos

  if (payload_len < 6) {
    return STATUS_ERROR_LENGTH;
  }

  uint32_t addr = read_u32_le(&payload[0]);
  uint16_t length_words = read_u16_le(&payload[4]);

  if (payload_len != 6u + 4u * (uint32_t)length_words) {
    return STATUS_ERROR_LENGTH;
  }

  if (length_words < 1 || length_words > 256 ||
      !addr_range_valid(addr, length_words) ||
      /* Como es una op de escritura, hay que cuidar la direccion de reset */
      range_hits_reset(addr, length_words)) {
    return STATUS_ERROR_INVALID_PARAM;
  }

  volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)addr;
  for (uint16_t i = 0; i < length_words; i++) {
    dst[i] = read_u32_le(&payload[6u + i * 4u]);
  }
  *resp_len = 0; /* No hay response */
  return STATUS_OK;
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

/* Bytes del arreglo / tamano de un elemento = cantidad de elementos */
#define CMD_TABLE_LEN (sizeof(cmd_table) / sizeof(cmd_table[0]))

typedef struct {
  uint8_t opcode;
  cmd_handler_t handler;
} cmd_entry_t;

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
    send_status_only(op, STATUS_ERROR_LENGTH);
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
