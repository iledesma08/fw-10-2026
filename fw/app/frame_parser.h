#ifndef FRAME_PARSER_H
#define FRAME_PARSER_H

#include <stdint.h>

typedef enum {
  ST_WAIT_HDR_0,
  ST_WAIT_HDR_1,
  ST_READ_LEN,
  ST_READ_BODY,
  ST_READ_FOOTER
} parser_state_t;

typedef struct {
  parser_state_t state;
  uint8_t len_buf[2];
  uint8_t len_idx;
  uint16_t expected_len;
  uint8_t body[1032]; /* OPCODE + PAYLOAD + CRC */
  uint16_t body_idx;
  uint8_t footer[2];
  uint8_t footer_idx;
  uint8_t prev_was_a5; /* para detectar A5 5A en trama */
  uint32_t last_rx;    /* timestamp de clock_cycles() */
} parser_ctx_t;

void parser_reset(parser_ctx_t *ctx, parser_state_t next_state);
void parser_feed(parser_ctx_t *ctx, uint8_t b);

void send_response(uint8_t op, uint8_t status, const uint8_t *data,
                   uint16_t data_len);
void send_status_only(uint8_t op, uint8_t status);

#endif /* FRAME_PARSER_H */
