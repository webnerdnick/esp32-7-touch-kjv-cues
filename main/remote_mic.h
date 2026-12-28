#pragma once

// The remote microphone: an AMOLED KJV Cues board that listens and
// transcribes, reached over ESP-NOW (protocol in link_proto.h). Its state
// (listening, status, level, transcript) is mirrored into live state, and
// each sentence it commits goes to on_segment, as if Soniox ran here.

#include <string>

using RemoteSegmentSink = void (*)(const std::string &segment);

// Call once Wi-Fi is started (ESP-NOW shares its radio).
void remote_mic_start(RemoteSegmentSink on_segment);

// A mic board has been heard in the last few seconds.
bool remote_mic_present();
std::string remote_mic_name();  // "AMOLED 1.8 (a1b2c3)", "" if none

// Listen / Stop on the mic board. No-op when none is present.
void remote_mic_set_listening(bool on);
