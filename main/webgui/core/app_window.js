function createSdAppWindowControls(runtime, button, documentRef) {
      const fallbackClass = 'sd-app-fullscreen';
      const rootClass = 'sd-app-window-fullscreen';
      const isFullscreen = () => documentRef.fullscreenElement === runtime ||
        runtime.classList.contains(fallbackClass);
      const updateButton = () => {
        const active = isFullscreen();
        button.textContent = active ? 'Exit full screen' : 'Full screen';
        button.setAttribute('aria-label', active
          ? 'Exit full-screen application view' : 'Show application full screen');
        button.setAttribute('aria-pressed', String(active));
      };
      const clearFallback = () => {
        runtime.classList.remove(fallbackClass);
        documentRef.documentElement.classList.remove(rootClass);
      };
      const onFullscreenChange = () => {
        if (documentRef.fullscreenElement !== runtime) clearFallback();
        updateButton();
      };
      documentRef.addEventListener('fullscreenchange', onFullscreenChange);
      updateButton();

      async function enter() {
        if (typeof runtime.requestFullscreen === 'function') {
          try {
            await runtime.requestFullscreen();
            updateButton();
            return;
          } catch (_) {
          }
        }
        runtime.classList.add(fallbackClass);
        documentRef.documentElement.classList.add(rootClass);
        updateButton();
      }

      async function exit() {
        if (documentRef.fullscreenElement === runtime &&
            typeof documentRef.exitFullscreen === 'function') {
          try {
            await documentRef.exitFullscreen();
          } catch (_) {
          }
        }
        clearFallback();
        updateButton();
      }

      return {
        toggle: async () => {
          if (isFullscreen()) await exit();
          else await enter();
        },
        exit
      };
    }

    function requestedSdAppIdFromLocation(locationRef = window.location) {
      return new URLSearchParams(locationRef.search).get('app') || '';
    }

    function clearSdAppLaunchRequest(locationRef = window.location, historyRef = window.history) {
      const url = new URL(locationRef.href);
      url.searchParams.delete('app');
      historyRef.replaceState(null, '', `${url.pathname}${url.search}${url.hash}`);
    }

    function openSdAppInNewTab(appId, windowRef = window) {
      if (typeof appId !== 'string' || !appId) return false;
      const url = new URL(windowRef.location.pathname, windowRef.location.origin);
      url.searchParams.set('app', appId);
      const openedWindow = windowRef.open(url.toString(), '_blank');
      if (!openedWindow) return false;
      try {
        openedWindow.opener = null;
      } catch (_) {
      }
      return true;
    }