# Device startup

Initializes NVS and the retained Vibe Mode entry before starting the display, GSP controller, and voice and reminder adapters. The application keeps the display and controller alive until reboot. The optional USB touch adapter uses Iris's pointer service and submits coordinates through GSP's diagnostic input API.

Failures while starting voice leave the touch flows usable. Device installs use the parent workspace's Mosaico command. No application-owned code writes the retained bootloader or Wi-Fi configuration.
