(() => {
  const rates = [30, 60, 120, 144];
  const defaultRate = 60;

  for (const select of document.querySelectorAll("[data-frame-rate-select]")) {
    select.replaceChildren(...rates.map((rate) =>
      new Option(rate + " FPS", String(rate), rate === defaultRate, rate === defaultRate)
    ));
  }

  for (const choices of document.querySelectorAll("[data-frame-rate-choices]")) {
    choices.replaceChildren(...rates.map((rate) => {
      const label = document.createElement("label");
      const input = document.createElement("input");
      input.type = "radio";
      input.name = "fps";
      input.value = rate;
      input.defaultChecked = rate === defaultRate;
      const text = document.createElement("span");
      text.textContent = rate + " FPS";
      label.append(input, text);
      return label;
    }));
  }
})();
