// Browser dialogs suspend the caller until the user submits or dismisses the modal.
#include <emscripten.h>

EM_ASYNC_JS(int, onlineGalShowChoice, (const char* title, const char* message,
                                      const char* const* labels, int count), {
    const buttons = [];
    for (let i = 0; i < count; ++i) {
        buttons.push(UTF8ToString(HEAPU32[(labels >> 2) + i]));
    }
    return await showGameDialog(UTF8ToString(title), UTF8ToString(message), buttons.length ? buttons : ['OK']);
});

EM_ASYNC_JS(char*, onlineGalShowPrompt, (const char* title, const char* message,
                                         const char* initial), {
    const result = await showGameDialog(UTF8ToString(title), UTF8ToString(message),
                                        ['OK', 'Cancel'], UTF8ToString(initial));
    return result === null ? 0 : stringToNewUTF8(result);
});
