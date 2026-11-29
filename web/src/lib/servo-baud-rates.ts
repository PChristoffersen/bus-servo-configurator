/* Baud rates selectable in the servo baud rate register, indexed by register code. */
export const SERVO_BAUD_RATES = [
  { code: 0, rate: 1000000 },
  { code: 1, rate: 500000 },
  { code: 2, rate: 250000 },
  { code: 3, rate: 128000 },
  { code: 4, rate: 115200 },
  { code: 5, rate: 76800 },
  { code: 6, rate: 57600 },
  { code: 7, rate: 38400 }
];
