#pragma once

// Main screen, 800x480 landscape:
//   top     status (mic board / Soniox / Wi-Fi), level meter, clock, settings
//   left    verses found so far, newest first; tap one to open it
//   right   the chapter reader (ui_reader.h) with the found verse highlighted
//   bottom  live transcript and the Listen / Stop button
// Call with the display lock held.
void ui_live_build();
