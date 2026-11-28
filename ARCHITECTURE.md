# Tuli architecture

Tuli runs on ESP-Mosaico with an ESP32-S31. Patient and Officer share the device's microphone, speaker, touchscreen, and left-slot camera. The laptop's Record Desk gives officers and clinicians a place to review what was captured and save their own records.

```mermaid
flowchart LR
    Build["ESP-IDF and GSP scenes"] --> Bundle["Tuli .irisfw package"]
    Bundle -->|"Install in Vibe Mode"| Device["ESP-Mosaico · ESP32-S31 · GSP"]
    Camera["Left-slot camera"] -->|"Live frames"| Device
    Device -->|"Status colors"| LEDs["Right-slot LED module"]
    Device <-->|"Microphone and speaker audio"| Agora["Agora RTC and Conversational AI"]
    Agora --> Models["Managed Deepgram Nova-3 · OpenAI GPT-4.1 mini · MiniMax Speech 2.6 Turbo"]
    Device <-->|"HTTPS · session control and RTC tokens"| Bridge["Node.js bridge on laptop"]
    Bridge <-->|"Start and end agents · consented Officer draft"| Agora
    Device -->|"Explicit Capture and send · JPEG"| Bridge
    Bridge -->|"Photo and temporary Officer draft"| Desk["Record Desk · local browser"]
    Desk --> Doctor["Doctor · reviewed reports and manual glucose entries"]
```

## How the flows work

- **Voice.** The bridge creates and closes Agora agents and issues short-lived RTC tokens. Audio travels directly between ESP-Mosaico and Agora RTC. Agora uses managed speech recognition, language generation, and speech synthesis, and handles interruption. Patient calls request opt-out from session data retention.
- **Officer notes.** After consent and call end, the bridge retrieves the officer's words into a temporary draft. Record Desk can import the latest draft for 15 minutes or until a new discussion starts. The officer reviews the draft before saving.
- **Camera and physical cues.** The board shows a local preview and uses brightness and frame movement for framing guidance. **Capture and send** freezes that frame, encodes it as a JPEG, and sends it to Record Desk for review. A supported right-slot module shows dim cyan for preview, amber for low light, and green when upload succeeds. **Insulin Helper → Show pen** uses its own local preview. **Read label and plan** closes that preview and plays the label-reading cue on the device.
- **Records.** The browser stores confirmed reports, their attached photos, and timestamped glucose values entered by hand. The Doctor view reads those saved records. Wound checklist guidance uses what people report.

This overview uses component names and data flows. The laptop endpoint, credentials, and device configuration are provisioned locally. Use demonstration data in the prototype.

[Build and install Tuli](README.md#build-and-install)
