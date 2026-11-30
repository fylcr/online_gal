        var logPanel = document.getElementById('log-panel');
        var logToggle = document.getElementById('log-toggle');
        var logEntries = document.getElementById('log-entries');
        var player = document.getElementById('player');
        var canvasEl = document.getElementById('canvas');
        var loadingEl = document.getElementById('loading');
        var errorOverlay = document.getElementById('error-overlay');
        var errorMsgEl = document.getElementById('error-message');
        var statusEl = document.getElementById('status-text');
        var progressEl = document.getElementById('progress-fill');
        var fullscreenToggle = document.getElementById('fullscreen-toggle');
        var audioResume = document.getElementById('audio-resume');
        var audioContexts = new Set();

        function audioNeedsResume(context) {
            return context.state === 'suspended' || context.state === 'interrupted';
        }

        function updateAudioButton() {
            audioResume.hidden = !Array.from(audioContexts).some(audioNeedsResume);
        }

        function resumeAudioContext(context) {
            if (audioNeedsResume(context)) {
                context.resume().then(updateAudioButton, updateAudioButton);
            }
        }

        // Emscripten's OpenAL creates its context lazily and keeps it private.
        for (const name of ['AudioContext', 'webkitAudioContext']) {
            if (typeof window[name] !== 'function') continue;
            window[name] = new Proxy(window[name], {
                construct(target, args, newTarget) {
                    const context = Reflect.construct(target, args, newTarget);
                    audioContexts.add(context);
                    context.addEventListener('statechange', function() {
                        if (context.state === 'closed') audioContexts.delete(context);
                        updateAudioButton();
                    });
                    if (navigator.userActivation?.hasBeenActive) resumeAudioContext(context);
                    updateAudioButton();
                    return context;
                },
            });
        }

        function unlockGameAudio(event) {
            if (event.isTrusted) audioContexts.forEach(resumeAudioContext);
        }

        // Touch pointers activate the document on release. Capture input before SDL handles it.
        window.addEventListener('pointerup', unlockGameAudio, true);
        window.addEventListener('keydown', unlockGameAudio, true);
        audioResume.addEventListener('click', unlockGameAudio);

        function toggleLog() {
            logPanel.hidden = !logPanel.hidden;
            logToggle.setAttribute('aria-expanded', String(!logPanel.hidden));
            if (!logPanel.hidden) logEntries.scrollTop = logEntries.scrollHeight;
        }

        function appendLog(level, args) {
            console[level].apply(console, args);
            var entry = document.createElement('span');
            entry.dataset.level = level;
            entry.textContent = '[' + level + '] ' + Array.prototype.join.call(args, ' ') + '\n';
            logEntries.appendChild(entry);
            if (logEntries.childElementCount > 1000) logEntries.firstElementChild.remove();
            if (!logPanel.hidden) logEntries.scrollTop = logEntries.scrollHeight;
        }

        function updateProgress(message, pct) {
            statusEl.textContent = message || '';
            if (typeof pct === 'number') progressEl.value = Math.min(100, Math.max(0, pct));
        }

        function reportEngineLifecycle(event) {
            if (window.parent !== window && location.origin !== 'null') {
                window.parent.postMessage('onlinegal:krkr:' + event, location.origin);
            }
        }

        function showError(message) {
            reportEngineLifecycle('failed');
            errorMsgEl.textContent = message || 'Unknown error';
            errorOverlay.hidden = false;
            loadingEl.hidden = true;
            appendLog('error', [message]);
        }

        function updateCanvasAspect() {
            if (canvasEl.width && canvasEl.height) {
                canvasEl.style.setProperty('--game-aspect', canvasEl.width / canvasEl.height);
            }
        }
        updateCanvasAspect();
        new MutationObserver(updateCanvasAspect).observe(canvasEl, { attributeFilter: ['width', 'height'] });

        document.getElementById('reload').addEventListener('click', function() { location.reload(); });
        logToggle.addEventListener('click', toggleLog);
        canvasEl.addEventListener('contextmenu', function(event) { event.preventDefault(); });
        canvasEl.addEventListener('pointerdown', function() { canvasEl.focus({ preventScroll: true }); });
        fullscreenToggle.hidden = !document.fullscreenEnabled;
        fullscreenToggle.addEventListener('click', async function() {
            try {
                if (document.fullscreenElement === player) await document.exitFullscreen();
                else await player.requestFullscreen();
                canvasEl.focus({ preventScroll: true });
            } catch (error) {
                appendLog('error', ['Fullscreen:', error.message]);
            }
        });
        document.addEventListener('fullscreenchange', function() {
            var active = document.fullscreenElement === player;
            fullscreenToggle.textContent = active ? '退出全屏' : '全屏';
            fullscreenToggle.setAttribute('aria-pressed', String(active));
        });

        var gameDialog = document.getElementById('game-dialog');
        var dialogInput = document.getElementById('dialog-input');
        var dialogActions = document.getElementById('dialog-actions');
        gameDialog.addEventListener('cancel', function(event) {
            event.preventDefault();
            gameDialog.close(String(dialogActions.childElementCount - 1));
        });

        function showGameDialog(title, message, buttons, initialValue) {
            return new Promise(function(resolve) {
                var textInput = typeof initialValue === 'string';
                document.getElementById('dialog-title').textContent = title;
                document.getElementById('dialog-message').textContent = message;
                dialogInput.hidden = !textInput;
                dialogInput.value = textInput ? initialValue : '';
                dialogActions.replaceChildren();
                buttons.forEach(function(label, index) {
                    var button = document.createElement('button');
                    button.type = 'submit';
                    button.value = String(index);
                    button.className = index === 0 ? 'btn btn-primary' : 'btn';
                    button.textContent = label;
                    dialogActions.appendChild(button);
                });
                // A modal keeps game clicks and keystrokes away from SDL while its script awaits a response.
                gameDialog.returnValue = String(buttons.length - 1);
                gameDialog.addEventListener('close', function() {
                    var index = Number(gameDialog.returnValue);
                    resolve(textInput ? (index === 0 ? dialogInput.value : null) : index);
                }, { once: true });
                gameDialog.showModal();
                if (textInput) {
                    dialogInput.focus();
                    dialogInput.select();
                } else {
                    dialogActions.firstElementChild.focus();
                }
            });
        }
