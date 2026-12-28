#pragma once
// Panel flotante nativo (WindowManager + widgets Android, todo por JNI).
void menuStart();   // lanza el hilo que crea el panel (idempotente)
void menuPoll();    // desde el hilo del loop (~10 Hz): lee widgets -> cfg()
