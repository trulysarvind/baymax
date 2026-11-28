# Device evidence camera

Patient and Officer use the left Mosaico camera module. The worker opens a
live RGB565 preview, samples brightness and sustained frame movement for
local framing prompts, freezes the chosen 416 × 224 frame, and encodes
that same view as a JPEG in PSRAM. The camera is released after Capture.

`app_evidence_preview()` starts or restarts the camera in the bounded
worker. `app_evidence_lock()` freezes the preview. The UI polls
`app_evidence_status()` and requests transmission with
`app_evidence_send()` as the second phase of the explicit Capture and
send action. Retake and Back discard the draft. The worker retains the frozen JPEG if an upload
fails so the user can retry.

The component uses the pinned `mosaico_module_camera` BSP component and
ESP-IDF's JPEG hardware driver. The upload uses the same HTTPS URL and
public certificate as the voice service and sends up to 512 KiB to
`POST /evidence`. Wi-Fi is owned by `app_voice`. The upload sends the JPEG
in bounded HTTPS writes to reduce internal DMA memory pressure after an
Agora call. A 2xx response indicates the desk received the JPEG.

## SC101IOT timing

The tested firmware includes the BSP SC101IOT pixel-clock patch. With
`esp_cam_sensor` 2.7.0, the patch may need whitespace-tolerant application
after the ESP-IDF component manager resolves the dependencies. From the
Vibe checkout on Windows, apply the bundled patch and rebuild.

~~~powershell
$TuliCameraPatch = (Resolve-Path 'submodule/esp-mosaico-bsp/components/mosaico_module_camera/patches/esp-cam-sensor-sc101iot-pclk-delay.patch').Path
git -C projects/tuli apply --no-index --ignore-space-change $TuliCameraPatch
~~~

After installation, a full power cycle can clear camera DMA state left by a
soft restart.
