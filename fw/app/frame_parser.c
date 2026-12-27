#include "frame_parser.h"
#include "cmd_handler.h"
#include "cmd_protocol_defs.h"
#include "strutils.h"
#include "uart1.h"
#include <stddef.h>

void parser_reset(parser_ctx_t *ctx, parser_state_t next_state) {
  ctx->state = next_state;
  ctx->len_idx = 0;
  ctx->expected_len = 0;
  ctx->body_idx = 0;
  ctx->footer_idx = 0;
  ctx->prev_was_a5 = 0;
}

void send_response(uint8_t op, uint8_t status, const uint8_t *data,
                   uint16_t data_len) {
  static uint8_t
      body[2 + 1024]; /* static -> .bss, no carga el stack y empieza en 0 */
  uint16_t body_len = 2 + data_len;
  uint16_t pkt_len = body_len + 1; /* incluye el byte de CRC */

  body[0] = op | OP_RESPONSE_FLAG;
  body[1] = status;
  if (data && data_len > 0) {
    for (uint16_t i = 0; i < data_len; i++) {
      body[2 + i] = data[i];
    }
  }

  uint8_t crc = str_crc8(body, body_len);

  uart1_putc(PKT_HEADER_0);
  uart1_putc(PKT_HEADER_1);
  uart1_putc((uint8_t)(pkt_len & 0xFF));
  uart1_putc((uint8_t)(pkt_len >> 8));
  uart1_write(body, body_len);
  uart1_putc(crc);
  uart1_putc(PKT_FOOTER_0);
  uart1_putc(PKT_FOOTER_1);
}

void send_status_only(uint8_t op, uint8_t status) {
  send_response(op, status, NULL, 0);
}

static void update_fsm(parser_ctx_t *ctx, uint8_t b) {
  switch (ctx->state) {
  case ST_WAIT_HDR_0:
    if (b == PKT_HEADER_0) {
      ctx->state = ST_WAIT_HDR_1;
    }
    break;

  case ST_WAIT_HDR_1:
    /* Si b == 0x5A, pasa al siguiente estado */
    if (b == PKT_HEADER_1) {
      parser_reset(ctx, ST_READ_LEN);
    }
    /* Si b != 0xA5, vuelve al inicio */
    else if (b != PKT_HEADER_0) {
      ctx->state = ST_WAIT_HDR_0;
    }
    /* Si b == 0xA5, se queda en ST_WAIT_HDR_1 */
    break;

  case ST_READ_LEN:
    /* Se guarda b (lo que llega por la UART) en la posicion actual y se
     * incrementa el index */
    ctx->len_buf[ctx->len_idx++] = b;
    /* Campo completo, se puede pasar al siguiente estado (si corresponde)*/
    if (ctx->len_idx == 2) {
      /* Rearme de entero de 16 bits little-endian */
      uint16_t len =
          (uint16_t)ctx->len_buf[0] | ((uint16_t)ctx->len_buf[1] << 8);
      /* Error de Length */
      if (len < 2 || len > 1032) {
        uart1_set_rts(0); /* Hay que frenar al host con RTS antes de cada tramo
                             en el que no se va a leer la UART */
        send_status_only(0, STATUS_ERROR_LENGTH); /* OP_RESP = 0x80 */
        parser_reset(ctx, ST_WAIT_HDR_0);
        uart1_set_rts(1); /* Volver a habilitarlo cuando se retoma la lectura */
      } else {
        /* Todo bien, siguiente estado */
        ctx->expected_len = len;
        ctx->state = ST_READ_BODY;
      }
    }
    break;

  case ST_READ_BODY:
    ctx->body[ctx->body_idx++] = b;
    if (ctx->body_idx == ctx->expected_len) {
      ctx->state = ST_READ_FOOTER;
    }
    break;

  case ST_READ_FOOTER:
    ctx->footer[ctx->footer_idx++] = b;
    if (ctx->footer_idx == 2) {
      uart1_set_rts(0);
      cmd_process_frame(ctx->body, ctx->expected_len,
                        ctx->footer); /* CRC, FOOTER, dispatch y TX */
      parser_reset(ctx, ST_WAIT_HDR_0);
      uart1_set_rts(1);
    }
    break;
  }
}

void parser_feed(parser_ctx_t *ctx, uint8_t b) {
  /* Paso 1: corte por nuevo HEADER (A5 5A) en medio de una trama */
  if (ctx->state >= ST_READ_LEN) {
    if (ctx->prev_was_a5 && b == PKT_HEADER_1) {
      /* Si todavía no llegó un OPCODE real (estamos en READ_LEN,
       * o body[0] era el propio 0xA5 de este nuevo header), va op = 0. */
      uint8_t op = (ctx->state == ST_READ_FOOTER || ctx->body_idx > 1)
                       ? ctx->body[0]
                       : 0;

      uart1_set_rts(0);
      send_status_only(op, STATUS_ERROR_LENGTH);
      parser_reset(ctx, ST_READ_LEN); /* el próximo byte ya es LENGTH nuevo */
      uart1_set_rts(1);
      return;
    }
    /* Paso 2: recordar si ESTE byte fue 0xA5 (para el próximo llamado) */
    ctx->prev_was_a5 = (b == PKT_HEADER_0);
  }
  /* Paso 3: FSM */
  update_fsm(ctx, b);
}
