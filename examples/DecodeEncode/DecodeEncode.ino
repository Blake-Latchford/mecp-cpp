#include <Arduino.h>
#include <mecp.h>
#include <string.h>

void setup() {
  Serial.begin(115200);

  const char *received = "MECP/0/M01 M06 need help 2pax 48.6520,20.1305";
  mecp_message_t message = {};
  if (mecp_decode(received, strlen(received), &message)) {
    Serial.print("severity ");
    Serial.println(message.severity);
    Serial.print("people ");
    Serial.println(message.pax);
    if (message.has_gps) {
      Serial.print("microdegrees ");
      Serial.print(message.lat_e6);
      Serial.print(",");
      Serial.println(message.lon_e6);
    }
    Serial.print("tail ");
    Serial.println(mecp_tail(&message));
  }

  mecp_message_t reply = {};
  reply.severity = MECP_ROUTINE;
  reply.code_count = 1;
  strcpy(reply.codes[0], "R03");
  reply.duration = 45;
  char wire[MECP_MAX_BYTES + 1] = {};
  if (mecp_encode(&reply, wire, sizeof wire) == MECP_ENCODED) Serial.println(wire); // MECP/3/R03 45min
}

void loop() {}
