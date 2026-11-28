# Voice and reminder audio

The firmware opens the microphone only during a requested Agora call. A worker owns the HTTPS session, short-lived RTC token, and Agora connection. The RTSA callback queues decoded PCM for a separate speaker task. The speaker task also plays the local reminder chime. The UI only submits commands and polls status.

Enable the live integration by adding the local HTTPS public certificate and configuring the URL during the build. The app uses read-only Vibe Mode Wi-Fi settings and a bounded call, without embedding Agora's signing credentials. If voice is unavailable, the device still runs the local touch flows.
