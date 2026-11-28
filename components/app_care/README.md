# Care controller

Owns the Patient and Officer views, reminder deadlines, and GSP lifecycle. The native simulator and device use the same care_flow.c and scene bundle. Device services are passed in as callbacks for monotonic time, voice, camera evidence, and the reminder chime.

Create a controller after opening the GSP scene and keep it for the lifetime of the UI. The event loop owns the flow state and calls the platform callbacks. Callbacks are nonblocking. Stop UI dispatch before destroying the controller. Reminder deadlines are monotonic milliseconds and live for the duration of the IDEA.

Select a profile from the home screen. Patient reminder deadlines remain active while the Officer view is open. Due alerts wait until the Patient view can show them.

The Patient wound check and Officer patient check reuse one camera screen. `evidence_preview` opens or restarts preview and receives the GSP handle, the 416 × 224 RGB565 canvas bind, and the Patient wound flag. Tapping **Capture and send** calls `evidence_lock` to freeze a frame. When the camera reports that frame ready, the controller calls `evidence_send` to share it with the laptop desk. The frozen frame stays on screen through the upload result. Accepted requests return true and publish their results through `evidence_status`. The controller polls it every 200 ms and reads `evidence_guide` during live preview for local framing hints. The camera platform owns the buffers and releases them when `evidence_end` closes the workflow.

The Patient checklist uses reported signs. It covers urgent signs, a new foot or toe wound in someone with diabetes, and wound changes or bites. [NHS guidance on cuts and grazes](https://www.nhs.uk/conditions/cuts-and-grazes/) · [NHS guidance on foot wounds](https://www.mcht.nhs.uk/our-services/community-services-ccicp/podiatry/foot-wounds)
