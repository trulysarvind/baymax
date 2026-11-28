# Tuli

Tuli is a voice-first care companion for the ESP-Mosaico. On the device, tap **Talk with Tuli** to choose an older adult check-in, a child check-in, or a quiet session with a caregiver present.

[Architecture overview](ARCHITECTURE.md)

Use the **Patient** and **Officer** controls on the home screen to switch roles. Patient opens the care flows. Officer offers a short voice readback for field observations and an explicit capture from the camera module in the left slot.

- **Older adult** uses short, respectful turns. It acknowledges resistance and can offer one smaller choice. A second refusal ends the nudge.
- **Child** uses simple questions and encourages a child who is worried or hurt to find a trusted grown-up.
- **Soothe** lowers the speaker level and slows Tuli's speech. The caregiver starts and ends the call and stays with the baby.
- **Wound check** offers a live camera preview, optional photo sharing, and a touch checklist. Answers guide the user toward emergency help, a clinician, or a follow-up reminder. Patients who report diabetes and a new foot or toe wound are directed to their clinic that day. [NHS cuts and grazes guidance](https://www.nhs.uk/conditions/Cuts-and-grazes/) · [CDC diabetes care schedule](https://www.cdc.gov/diabetes/treatment/your-diabetes-care-schedule.html)
- **Insulin Helper → Show pen** opens a local live preview with framing cues. For a demonstration, use an ordinary pen as a prop. **Read label and plan** closes the preview, speaks a short label-check prompt, and gives the patient a three-second pause to read. The helper preview stays on the device. **Reminders** on the same screen can run three independent one-time countdowns for water, a dressing check, or a check-in. Tuli must stay open. When an alert appears, mark it done or snooze it for five minutes.

## Voice setup

Tuli uses Agora-managed Deepgram Nova-3, OpenAI GPT-4.1 mini, and MiniMax Speech 2.6 Turbo. Each mode uses its own pace and conversation instructions. Adult check-ins mirror casual phrasing and use a volunteered nickname during the call. Officer mode reads back the key fact and preserves whether someone reported it or the officer saw it. Agora handles interruption and semantic end-of-turn detection. The adult mode also enables speaker locking. [Agora managed mode](https://docs.agora.io/en/ai/build/managed-mode) · [Agora Voice Agent API](https://docs.agora.io/en/api-reference/api-ref/conversational-ai/join)

The board uses its own microphone, speaker, and the Agora RTSA S31 reference library. A small HTTPS service on the development computer opens and closes Agora sessions and issues short-lived RTC tokens. Audio goes directly between the board and Agora. The service keeps the App Certificate local. Patient sessions request that Agora disable session data retention. **Discuss a note** asks for consent before enabling Agora conversation history. On call end, the service retrieves the officer's words for a draft on the laptop. The latest draft can be imported for 15 minutes or until another discussion starts. The device reads the Wi-Fi network saved in Vibe Mode.

The service requests G.722 for the S31 decoder. It also enables cloud echo cancellation using the microphone and the speaker reference sent by the board. [Agora cloud audio processing](https://docs.shengwang.cn/ai/build/harden-and-optimize/cloud-3a)

Run the service from this project's directory on the same trusted Wi-Fi network as the board. Set `$TuliHost` and `$TuliBoard` to the laptop and board's IP addresses, then point `$TuliAgoraEnv` at your local Agora environment file. On the first setup, generate a new certificate and key with OpenSSL before building.

~~~powershell
openssl req -x509 -newkey rsa:2048 -nodes -days 30 -keyout voice/tuli-voice-key.pem -out voice/tuli-voice-cert.pem -subj "/CN=$TuliHost" -addext "subjectAltName=IP:$TuliHost"
'CONFIG_TULI_VOICE_URL="https://{0}:8743"' -f $TuliHost | Set-Content -Encoding ascii sdkconfig.local.defaults
npm --prefix voice ci
.\voice\start-local.ps1 -AgoraEnv $TuliAgoraEnv -HostAddress $TuliHost -DeviceAddress $TuliBoard
~~~

The Agora environment file needs **AGORA_APP_ID** and **AGORA_APP_CERTIFICATE**. Keep it and the private PEM outside Git. Update the launcher if the board's address changes. If the laptop's address or certificate changes, update the local build configuration, rebuild, and reinstall.

The optional local voice build consumes AOSL and the S31 RTSA library from the workshop's [board reference](https://github.com/junlon2006/mybot-esp32s31/tree/81b34709d3a3fe2e1e9cbb0aef0e1c799326e1bb). Its default path is .toolchain/mybot-esp32s31 beside the Vibe checkout. TULI_AGORA_SDK can select another checkout at the same revision. See the reference's third-party notices before distributing a binary containing RTSA.

## Build and install

Place this repository inside the pinned ESP-Mosaico Vibe workspace at `projects/tuli`. From a directory where you want to keep the two checkouts, run the following.

~~~powershell
git clone https://github.com/esp-mosaico/esp-mosaico-vibe.git
Set-Location esp-mosaico-vibe
git checkout 1fbf0f704e8a30d2acdc7d4416d5895cfc96dd45
git submodule update --init --recursive -- submodule/esp-mosaico-bsp submodule/esp-mosaico-utils
git clone https://github.com/trulysarvind/baymax.git projects/tuli
~~~

From the parent Vibe workspace, activate ESP-IDF commit **7b9cc1ac79f865983f59bb8ff3ff43eb74ff1dbe** with its esp32s31 tools. The Vibe checkout pins GSP 1.5.1 and GSPC 0.6.1. A local build includes voice when voice/tuli-voice-cert.pem is present and the private HTTPS URL is configured in sdkconfig.local.defaults.

See the [SC101IOT camera timing setup](components/app_evidence/README.md#sc101iot-timing) if the camera returns a frame timeout.

With the toolchain installed alongside the Vibe checkout, start from the Vibe checkout in PowerShell.

~~~powershell
$TuliToolchain = (Resolve-Path ../.toolchain).Path
$env:IDF_TOOLS_PATH = Join-Path $TuliToolchain 'tools'
$env:IDF_CONFIGDEP_ENABLE = '0'
$env:GSPC_EXECUTABLE = Join-Path $TuliToolchain 'gspc/gspc.exe'
$env:ESP_IRIS_PYTHON = Join-Path $env:LOCALAPPDATA 'esp-mosaico/runtimes/esp-iris/d8e5a6b85341ab6c/py3.12/Scripts/python.exe'
& (Join-Path $TuliToolchain 'idf/export.ps1')
python (Join-Path $TuliToolchain 'idf/tools/idf.py') -C projects/tuli system-update-bundle
~~~

~~~powershell
python mosaico.py project sim --project projects/tuli --interactive
python mosaico.py iris system-update --project projects/tuli
~~~

The system update produces build/tuli-system-update.irisfw in this project. The CMake target system-update-bundle builds the package locally when ESP_IRIS_PYTHON points to the Iris host environment. The bundle contains the application, scene resources, and partition table. A development build can enable CONFIG_TULI_USB_TEST_TOUCH for touch replay over USB. It defaults to off.

From the Tuli project directory, install an existing package through Vibe Mode.

~~~powershell
python ../../mosaico.py iris system-update --bundle build/tuli-system-update.irisfw
python ../../mosaico.py iris device-status --json
~~~

On the workshop board, Vibe Mode 0.4.1 finished writing the new layout and then reported an app size validation error against the old slot. Iris inventory showed the new partition table. Restarting the same board with `iris restart` loaded that table and booted Tuli. Use the live device status to confirm the application version and identity after a restart.

## Demo

Start the older adult voice mode and say, “I don't want another lecture about drinking water.” If Tuli offers a smaller option, interrupt with, “I'd rather wait.” Listen for whether it stops speaking and accepts the decision. Ask a second person to talk in the background while the main speaker continues.

Start a separate **Soothe with a caregiver** session. Ask, “Could you keep it really quiet and say something gentle?” Then interrupt with, “That's enough.” Listen for a softer pace and whether it leaves room for the caregiver. Use an adult to act out the demo.

Use **Wound check** to try the emergency, worsening, and no reported warning sign paths separately. Under **Reminders**, set a one-minute water reminder, return home, wait for the chime, and try **Snooze 5 minutes**.

The wound flow uses user observations. Tuli does not supervise children, contact a caregiver, or provide a clinical assessment.

## Laptop record desk

Run this from the Tuli project directory.

~~~powershell
python -m http.server 8765 --bind 127.0.0.1 --directory record-desk
~~~

Open [Tuli Record Desk](http://127.0.0.1:8765/) in the browser. For an officer's spoken note, select **Officer → Discuss a note** on the board. Say what you observed, let Tuli read it back, and end the call. On the laptop, choose **Field response → Record → Import officer note**. Review or edit the draft before saving it.

**Doctor** shows saved care and field reports with their sources and photos. It also keeps timestamped glucose readings entered by hand, grouped by case label and unit. A meter or continuous glucose monitor integration would require a supported device feed. The desk saves confirmed reports and readings in this browser.

To use the board camera, select **Patient → Wound check** or **Officer → Check patient**. Frame the area in the live preview and listen for the board's lighting and steadiness cues. Tap **Capture and send** to freeze the preview and send that still to the laptop. Keep **Care handoff → Record** open in Record Desk to start an empty draft when a new wound photo arrives. Add your observations and save the draft. Open the saved entry in **Review** to print the report with its photo. **Use Mosaico photo** is also available for manual attachment. Saved photos stay linked to their browser records.

With a supported Matrix LED or Interaction module in the right slot, a dim cyan light marks preview, amber signals low light, and green confirms the upload. The camera stays in the left slot.
