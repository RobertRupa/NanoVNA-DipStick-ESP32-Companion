"use strict";

const assert = require("node:assert/strict");
const { decodeColorBands, decodeSmdCode, formatResistance } = require("../docs/electrical-kb/assets/js/electrical-tools.js");

assert.deepEqual(decodeColorBands(["brown", "black", "red", "gold"]), {
  ohms: 1000,
  significantDigits: 10,
  multiplierExponent: 2,
  tolerancePercent: 5,
  formatted: "1 kΩ ±5%",
});
assert.equal(decodeColorBands(["green", "blue", "brown", "brown"]).ohms, 560);
assert.equal(decodeColorBands(["red", "violet", "black", "red", "brown"]).ohms, 27000);
assert.equal(decodeColorBands(["brown", "black", "gold", "silver"]).tolerancePercent, 10);
assert.equal(decodeColorBands(["brown", "black", "red", "none"]).tolerancePercent, 20);

assert.equal(decodeSmdCode("472").ohms, 4700);
assert.equal(decodeSmdCode("1001").ohms, 1000);
assert.equal(decodeSmdCode("000").ohms, 0);
assert.equal(decodeSmdCode("4R7").ohms, 4.7);
assert.equal(decodeSmdCode("R68").ohms, 0.68);
assert.equal(decodeSmdCode("47R").ohms, 47);
assert.equal(formatResistance(1e6), "1 MΩ");

for (const colors of [null, [], ["brown", "black", "red"], ["black", "black", "red", "gold"],
  ["pink", "black", "red", "gold"], ["brown", "black", "pink", "gold"],
  ["brown", "black", "red", "none", "brown"]]) {
  assert.throws(() => decodeColorBands(colors));
}
for (const code of ["", "47", "1R", "12345", "4.7", "ABCD", "12R3A", "R"]) {
  assert.throws(() => decodeSmdCode(code));
}
assert.throws(() => decodeSmdCode(null));
assert.throws(() => formatResistance(-1));

console.log("Electrical KB decoder tests passed.");