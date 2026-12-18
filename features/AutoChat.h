#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// features/AutoChat.h — Persona-Chatbot (extern, ohne Injection)
//
// Liest CS2s console.log (CS2 mit -condebug starten) und antwortet auf
// Team-/All-Chat per Tastatur-Simulation (Y/U + Text + Enter). Die Persona
// (Friendly/Angry/Toxic) und der Modellname kommen aus der Config.
//
// Thread-Funktion; wird in app/App.cpp gestartet/gestoppt.
// ─────────────────────────────────────────────────────────────────────────────
void AutoChatThread();
