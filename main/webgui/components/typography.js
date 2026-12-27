const WEBGUI_FONT_SIZE_OPTIONS = [16, 18, 20, 22, 24, 28, 32];

function applyWebguiFontSize(value) {
  const fontSize = Number(value);
  if (!WEBGUI_FONT_SIZE_OPTIONS.includes(fontSize)) return null;
  document.documentElement.style.fontSize = `${fontSize}px`;
  document.documentElement.style.setProperty('--bitmap-font-scale', String(fontSize / 16));
  return fontSize;
}

function bitmapTypographyRole(element) {
  if (element.dataset.fontRole) return element.dataset.fontRole;
  if (element.matches('.metric strong')) return 'metric';
  if (element.matches('h1, h2')) return 'heading';
  if (element.matches('h3, summary')) return 'label';
  if (element.matches('button')) return 'compact';
  return '';
}

function clearBitmapTypography(root = document) {
  const elements = root.querySelectorAll?.('[data-bitmap-font-fallback]') || [];
  for (const element of elements) {
    const text = element.dataset.bitmapFontFallback;
    element.replaceChildren(document.createTextNode(text));
    delete element.dataset.bitmapFontFallback;
  }
}

async function applyBitmapTypography(root = document) {
  if (!sdActiveFontSet || !sdActiveThemeTokens ||
      !('maskImage' in document.documentElement.style)) return;
  const elements = root.querySelectorAll?.('h1, h2, h3, summary, button, .metric strong') || [];
  const themeId = sdActiveTheme.id;
  for (const element of elements) {
    if (element.matches('.sd-app-sidebar-toggle')) continue;
    const existingText = element.dataset.bitmapFontFallback;
    if (existingText !== undefined) {
      if (element.textContent === existingText && element.querySelector('.bitmap-font-render')) continue;
      delete element.dataset.bitmapFontFallback;
    }
    if (element.children.length || element.closest('template')) continue;
    const role = bitmapTypographyRole(element);
    const fontName = sdActiveThemeTokens.typography.roles[role];
    const text = element.textContent.replace(/\s+/g, ' ').trim();
    if (!fontName || !text || Array.from(text).length > 64) continue;

    try {
      const {metrics, image, objectUrl} = await loadBitmapFont(fontName);
      if (!sdActiveThemeTokens || sdActiveTheme.id !== themeId) return;
      const glyphs = new Map(metrics.glyphs
        .filter(glyph => typeof glyph.character === 'string')
        .map(glyph => [glyph.character, glyph]));
      const fallbackGlyph = glyphs.get('?');
      const scale = metrics.bitmapScale || 1;
      const rendered = document.createElement('span');
      rendered.className = 'bitmap-font-render';
      rendered.setAttribute('aria-hidden', 'true');
      rendered.style.height = `${metrics.lineHeight}px`;
      for (const character of Array.from(text)) {
        const candidate = glyphs.get(character);
        const glyph = character === ' '
          ? candidate
          : candidate?.atlas?.width > 0 && candidate.atlas.height > 0 ? candidate : fallbackGlyph;
        if (!glyph) continue;
        const advance = glyph.advance / scale;
        const box = document.createElement('span');
        box.className = 'bitmap-font-glyph';
        box.style.width = `${advance}px`;
        box.style.height = `${metrics.lineHeight}px`;
        box.style.backgroundColor = 'transparent';
        box.style.overflow = 'visible';
        if (glyph.atlas?.width > 0 && glyph.atlas?.height > 0) {
          const bitmap = document.createElement('span');
          bitmap.className = 'bitmap-font-glyph-image';
          bitmap.style.left = `${glyph.xOffset / scale}px`;
          bitmap.style.top = `${glyph.yOffset / scale}px`;
          bitmap.style.width = `${glyph.atlas.width / scale}px`;
          bitmap.style.height = `${glyph.atlas.height / scale}px`;
          bitmap.style.backgroundColor = getComputedStyle(element).color;
          bitmap.style.maskImage = `url("${objectUrl}")`;
          bitmap.style.webkitMaskImage = `url("${objectUrl}")`;
          bitmap.style.maskSize = `${image.naturalWidth / scale}px ${image.naturalHeight / scale}px`;
          bitmap.style.webkitMaskSize = bitmap.style.maskSize;
          bitmap.style.maskPosition = `${-glyph.atlas.x / scale}px ${-glyph.atlas.y / scale}px`;
          bitmap.style.webkitMaskPosition = bitmap.style.maskPosition;
          bitmap.style.maskRepeat = 'no-repeat';
          bitmap.style.webkitMaskRepeat = 'no-repeat';
          box.append(bitmap);
        }
        rendered.append(box);
      }
      const accessibleText = document.createElement('span');
      accessibleText.className = 'visually-hidden';
      accessibleText.textContent = text;
      element.dataset.bitmapFontFallback = text;
      element.replaceChildren(rendered, accessibleText);
    } catch (_) {
      continue;
    }
  }
}

function observeBitmapTypography() {
  const observer = new MutationObserver(records => {
    for (const record of records) {
      const target = record.target.nodeType === Node.ELEMENT_NODE
        ? record.target : record.target.parentElement;
      if (!target?.matches?.('[data-bitmap-font-fallback]')) continue;
      if (target.textContent !== target.dataset.bitmapFontFallback)
        delete target.dataset.bitmapFontFallback;
    }
    applyBitmapTypography().catch(() => {});
  });
  observer.observe(document.body, {childList: true, characterData: true, subtree: true});
  return observer;
}