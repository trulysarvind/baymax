import { randomBytes } from "node:crypto";
import agoraToken from "agora-token";
import { profilePrompt, profiles } from "./profiles.mjs";

const { ConvoAITokenBuilder, RtcTokenBuilder, RtcRole } = agoraToken;
export const sessionLimitSeconds = 180;
const tokenLifetime = sessionLimitSeconds + 120;
const agentUid = 1001;
const boardUid = 1002;

export function createAgora({ appId, certificate }) {
  if (!/^[0-9a-f]{32}$/i.test(appId ?? "") || !/^[0-9a-f]{32}$/i.test(certificate ?? "")) {
    throw new Error("Provide the Agora App ID and App Certificate in a local .env file.");
  }
  const base = "https://api.agora.io/api/conversational-ai-agent/v2/projects/" + appId;

  function agentToken(channel) {
    return ConvoAITokenBuilder.buildToken(
      appId, certificate, channel, String(agentUid), tokenLifetime, tokenLifetime,
    );
  }

  async function request(path, method, accessToken, body, timeoutMs = 10_000) {
    const response = await fetch(base + path, {
      method,
      headers: { authorization: 'agora token="' + accessToken + '"', "content-type": "application/json" },
      body: body === undefined ? undefined : JSON.stringify(body),
      signal: AbortSignal.timeout(timeoutMs),
    });
    const payload = await response.json().catch(() => null);
    if (!response.ok) {
      const code = String(payload?.code ?? payload?.reason ?? "")
        .replace(/[^a-z0-9_-]/gi, "").slice(0, 32);
      throw new Error("Agora " + method + " failed (HTTP " + response.status + (code ? ", " + code : "") + ").");
    }
    return payload;
  }

  async function start(mode, captureOfficerDraft = false) {
    if (!Object.hasOwn(profiles, mode)) throw new Error("Unknown voice mode.");
    const profile = profiles[mode];
    const channel = "tuli-" + randomBytes(12).toString("hex");
    const token = agentToken(channel);
    const body = {
      name: channel,
      properties: {
        channel,
        token,
        agent_rtc_uid: String(agentUid),
        remote_rtc_uids: [String(boardUid)],
        idle_timeout: 30,
        asr: {
          credential_mode: "managed",
          vendor: "deepgram",
          params: { url: "wss://api.deepgram.com/v1/listen", model: "nova-3", language: "en-US" },
        },
        llm: {
          credential_mode: "managed",
          vendor: "openai",
          url: "https://api.openai.com/v1/chat/completions",
          style: "openai",
          params: { model: "gpt-4.1-mini" },
          system_messages: [{ role: "system", content: profilePrompt(profile) }],
          greeting_message: profile.greeting,
          greeting_configs: { interruptable: true },
          failure_message: "I'm having trouble hearing you. You can try again or end this call.",
          max_history: 12,
        },
        tts: {
          credential_mode: "managed",
          vendor: "minimax",
          params: {
            url: "wss://api.minimax.io/ws/v1/t2a_v2",
            model: "speech-2.6-turbo",
            voice_setting: { voice_id: "English_captivating_female1", speed: profile.pace },
          },
        },
        advanced_features: { enable_sal: mode === "adult" },
        ...(mode === "adult" ? { sal: { sal_mode: "locking" } } : {}),
        turn_detection: {
          mode: "config",
          config: {
            speech_threshold: mode === "soothe" ? 0.65 : 0.5,
            end_of_speech: {
              mode: "semantic",
              semantic_config: { silence_duration_ms: profile.silenceMs, max_wait_ms: 3000, pause_state_enabled: true },
            },
          },
        },
        interruption: { enable: true, mode: "start_of_speech" },
        parameters: {
          opt_out: !(mode === "officer" && captureOfficerDraft),
          // The S31 RTSA library decodes G.722 and sends interleaved mic and speaker reference audio.
          output_audio_codec: "G722",
          rtc: { subscribe_audio_num_of_channels: 2 },
          audio3a_downstream: {
            interleaved_reverse_stream: true,
            sample_rate: 16000,
            passthrough: false,
            enable_aec: true,
          },
        },
      },
    };
    const result = await request("/join", "POST", token, body);
    if (!result?.agent_id) throw new Error("Agora did not return a session ID.");
    return {
      appId, channel, agentId: result.agent_id, boardUid, agentUid,
      rtcToken: RtcTokenBuilder.buildTokenWithUid(
        appId, certificate, channel, boardUid, RtcRole.PUBLISHER, tokenLifetime, tokenLifetime,
      ),
    };
  }

  function stop(session) {
    return request("/agents/" + encodeURIComponent(session.agentId) + "/leave", "POST", agentToken(session.channel));
  }

  function history(session) {
    return request("/agents/" + encodeURIComponent(session.agentId) + "/history", "GET",
      agentToken(session.channel), undefined, 2500);
  }

  return { start, stop, history };
}
