#include <Arduino.h>
#include <mecp.h>

void setup() {
  Serial.begin(115200);

  const char *received = "MECP/0/M01 M06 need help 2pax 48.6520,20.1305";
  mecp::Message message;
  if (mecp::Message::decode(received, message)) {
    Serial.print("severity ");
    Serial.println(static_cast<int>(message.severity()));
    Serial.print("people ");
    Serial.println(message.pax());
    if (message.has_gps()) {
      Serial.print("microdegrees ");
      Serial.print(message.lat_e6());
      Serial.print(",");
      Serial.println(message.lon_e6());
    }
    Serial.print("tail ");
    Serial.println(message.tail());
  }

  mecp::Builder reply;
  reply.set_severity(mecp::Severity::routine);
  reply.add_code("R03");
  reply.set_duration(std::chrono::minutes(45));
  char wire[mecp::max_bytes + 1];
  if (reply.encode(wire, sizeof wire) == mecp::EncodeResult::encoded)
    Serial.println(wire); // MECP/3/R03 45min
}

void loop() {}
