void setup() {
  pinMode(2, OUTPUT);
  pinMode(5, OUTPUT);
  pinMode(4, OUTPUT);
  pinMode(6, OUTPUT);

  delay(3000);

  // Left motors
  digitalWrite(2, HIGH);
  analogWrite(5, 55);
  delay(1000);
  digitalWrite(2, LOW);
  analogWrite(5, 0);

  delay(2000);

  // Right motors
  digitalWrite(4, HIGH);
  analogWrite(6, 55);
  delay(1000);
  digitalWrite(4, LOW);
  analogWrite(6, 0);
}

void loop() {}
