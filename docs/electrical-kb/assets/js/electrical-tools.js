((root, factory) => {
  "use strict";

  const tools = factory();
  if (typeof module === "object" && module.exports) module.exports = tools;
  else root.ElectricalTools = tools;
})(typeof globalThis === "undefined" ? window : globalThis, () => {
  "use strict";

  const DIGITS = Object.freeze({
    black: 0,
    brown: 1,
    red: 2,
    orange: 3,
    yellow: 4,
    green: 5,
    blue: 6,
    violet: 7,
    grey: 8,
    white: 9,
  });
  const MULTIPLIERS = Object.freeze({
    black: 0,
    brown: 1,
    red: 2,
    orange: 3,
    yellow: 4,
    green: 5,
    blue: 6,
    violet: 7,
    grey: 8,
    white: 9,
    gold: -1,
    silver: -2,
  });
  const TOLERANCES = Object.freeze({
    brown: 1,
    red: 2,
    green: 0.5,
    blue: 0.25,
    violet: 0.1,
    grey: 0.05,
    gold: 5,
    silver: 10,
    none: 20,
  });
  const COLOR_LABELS = Object.freeze({
    black: "Black",
    brown: "Brown",
    red: "Red",
    orange: "Orange",
    yellow: "Yellow",
    green: "Green",
    blue: "Blue",
    violet: "Violet",
    grey: "Grey",
    white: "White",
    gold: "Gold",
    silver: "Silver",
    none: "No band",
  });
  const hasOwn = (object, key) => Object.prototype.hasOwnProperty.call(object, key);

  function formatResistance(ohms) {
    if (!Number.isFinite(ohms) || ohms < 0)
      throw new Error("Resistance must be a finite, non-negative value.");
    if (ohms === 0) return "0 Ω";
    const divisor = ohms >= 1e6 ? 1e6 : ohms >= 1e3 ? 1e3 : 1;
    const unit = divisor === 1e6 ? "MΩ" : divisor === 1e3 ? "kΩ" : "Ω";
    return `${Number((ohms / divisor).toPrecision(4))} ${unit}`;
  }

  function decodeColorBands(colors) {
    if (!Array.isArray(colors) || ![4, 5].includes(colors.length))
      throw new Error("Select all four or five resistor bands.");
    const bands = colors.map((color) => typeof color === "string" ? color.trim().toLowerCase() : "");
    const significantCount = bands.length - 2;
    const significantBands = bands.slice(0, significantCount);
    if (significantBands.some((color) => !hasOwn(DIGITS, color)))
      throw new Error("Significant bands must use a digit color from black to white.");
    if (DIGITS[significantBands[0]] === 0)
      throw new Error("The first significant band cannot be black.");

    const multiplier = bands[significantCount];
    if (!hasOwn(MULTIPLIERS, multiplier))
      throw new Error("The multiplier band color is not valid.");
    const toleranceBand = bands[significantCount + 1];
    if (!hasOwn(TOLERANCES, toleranceBand) ||
        (toleranceBand === "none" && bands.length !== 4))
      throw new Error("The tolerance band color is not valid for this band count.");

    const significantDigits = Number(significantBands.map((color) => DIGITS[color]).join(""));
    const ohms = significantDigits * (10 ** MULTIPLIERS[multiplier]);
    const tolerancePercent = TOLERANCES[toleranceBand];
    return {
      ohms,
      significantDigits,
      multiplierExponent: MULTIPLIERS[multiplier],
      tolerancePercent,
      formatted: `${formatResistance(ohms)} ±${tolerancePercent}%`,
    };
  }

  function decodeSmdCode(rawCode) {
    if (typeof rawCode !== "string")
      throw new Error("Enter a three- or four-character SMD code.");
    const code = rawCode.trim().toUpperCase();
    let ohms;

    if (/^\d{3,4}$/.test(code)) {
      const significantDigits = Number(code.slice(0, -1));
      const multiplierExponent = Number(code.slice(-1));
      ohms = significantDigits * (10 ** multiplierExponent);
    } else {
      const match = /^(\d{0,3})R(\d{0,3})$/.exec(code);
      if (!match || match[0].length < 3 || match[0].length > 4 ||
          (match[1].length + match[2].length < 1))
        throw new Error("Use a three- or four-digit SMD code, or R to mark its decimal point.");
      ohms = Number(`${match[1] || "0"}.${match[2] || "0"}`);
    }

    if (!Number.isFinite(ohms)) throw new Error("The SMD code is outside the supported range.");
    return { code, ohms, formatted: formatResistance(ohms) };
  }

  function makeOption(value, label) {
    const option = document.createElement("option");
    option.value = value;
    option.textContent = label;
    return option;
  }

  function mountColorDecoder(form) {
    const countSelect = form.querySelector("[name='bandCount']");
    const bandFields = form.querySelector("[data-band-fields]");
    const result = form.querySelector("[data-color-result]");
    const digitOptions = Object.keys(DIGITS).map((color) => [color, COLOR_LABELS[color]]);
    const multiplierOptions = Object.keys(MULTIPLIERS).map((color) => [color, COLOR_LABELS[color]]);
    const toleranceOptions = Object.keys(TOLERANCES).map((color) => [color, COLOR_LABELS[color]]);

    function renderBands() {
      const previous = [...bandFields.querySelectorAll("select")].map((select) => select.value);
      const count = Number(countSelect.value);
      const significantCount = count - 2;
      bandFields.replaceChildren();

      for (let index = 0; index < count; index += 1) {
        const role = index < significantCount ? "significant digit" :
          index === significantCount ? "multiplier" : "tolerance";
        const options = role === "significant digit" ? digitOptions :
          role === "multiplier" ? multiplierOptions : toleranceOptions.filter(([color]) => color !== "none" || count === 4);
        const label = document.createElement("label");
        label.textContent = `Band ${index + 1} — ${role}`;
        const select = document.createElement("select");
        select.name = `colorBand${index + 1}`;
        select.setAttribute("aria-label", `Band ${index + 1}, ${role}`);
        for (const [value, title] of options) select.append(makeOption(value, title));
        const preferred = previous[index] ||
          (role === "multiplier" ? "red" : role === "tolerance" ? "gold" : index === 0 ? "brown" : "black");
        select.value = options.some(([value]) => value === preferred) ? preferred : options[0][0];
        label.append(select);
        bandFields.append(label);
      }
    }

    countSelect.addEventListener("change", renderBands);
    renderBands();
    form.addEventListener("submit", (event) => {
      event.preventDefault();
      try {
        const colors = [...bandFields.querySelectorAll("select")].map((select) => select.value);
        const decoded = decodeColorBands(colors);
        result.dataset.error = "false";
        result.textContent = `${decoded.formatted} (${decoded.ohms} Ω nominal)`;
      } catch (error) {
        result.dataset.error = "true";
        result.textContent = error.message;
      }
    });
  }

  function mountSmdDecoder(form) {
    const input = form.querySelector("[name='smdCode']");
    const result = form.querySelector("[data-smd-result]");
    form.addEventListener("submit", (event) => {
      event.preventDefault();
      try {
        const decoded = decodeSmdCode(input.value);
        result.dataset.error = "false";
        result.textContent = `${decoded.formatted} (${decoded.ohms} Ω)`;
      } catch (error) {
        result.dataset.error = "true";
        result.textContent = error.message;
      }
    });
  }

  function mount(root = document) {
    const colorForm = root.querySelector("[data-color-code-form]");
    if (colorForm && !colorForm.dataset.mounted) {
      colorForm.dataset.mounted = "true";
      mountColorDecoder(colorForm);
    }
    const smdForm = root.querySelector("[data-smd-code-form]");
    if (smdForm && !smdForm.dataset.mounted) {
      smdForm.dataset.mounted = "true";
      mountSmdDecoder(smdForm);
    }
  }

  return { decodeColorBands, decodeSmdCode, formatResistance, mount };
});