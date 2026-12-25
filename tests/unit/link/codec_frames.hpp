#pragma once

// Frames recorded from python-socketio 5.16.3 with python-engineio 4.13.3 (websocket transport, namespace
// /obs-microphone), in the order they arrived. The session ids are replaced, the values are made up.
namespace frames {

inline constexpr const char *kOpen =
	R"js(0{"sid":"neutral-sid","upgrades":[],"pingTimeout":20000,"pingInterval":3000,"maxPayload":1000000})js";
inline constexpr const char *kConnect = R"js(40/obs-microphone,{"sid":"neutral-sid"})js";
inline constexpr const char *kAuthAck =
	R"js(43/obs-microphone,1[{"ok":true,"channel":{"id":42,"name":"streamer"},"latest_version":"1.2.0"}])js";
inline constexpr const char *kListening = R"js(42/obs-microphone,["asr_status",{"state":"listening"}])js";
inline constexpr const char *kStartAck = R"js(43/obs-microphone,2[{"ok":true,"error":null}])js";
inline constexpr const char *kPartial = R"js(42/obs-microphone,["asr_partial",{"text":"hello wor"}])js";
inline constexpr const char *kSegment =
	R"js(42/obs-microphone,["asr_segment",{"utterance_id":"u1","text":"\u043f\u0440\u0438\u0432\u0435\u0442 \"\u043c\u0438\u0440\" [1] {2} \\ \ud83d\ude00"}])js";
inline constexpr const char *kSegmentText =
	R"js({"utterance_id":"u1","text":"\u043f\u0440\u0438\u0432\u0435\u0442 \"\u043c\u0438\u0440\" [1] {2} \\ \ud83d\ude00"})js";
inline constexpr const char *kSegmentFailed =
	R"js(42/obs-microphone,["asr_segment_failed",{"utterance_id":"u1","error":"no_audience"}])js";
inline constexpr const char *kUnknownName =
	R"js(42/obs-microphone,["something_new",{"a":[1,-2500.0,true,false,null]}])js";
inline constexpr const char *kBytesHeader = R"js(451-/obs-microphone,["with_bytes",{"_placeholder":true,"num":0}])js";
inline constexpr const char kBytes[] = "\x01\x02\x03\x04";
inline constexpr const char *kTakenOver =
	R"js(42/obs-microphone,["asr_status",{"state":"error","error":"taken_over"}])js";
inline constexpr const char *kStopped = R"js(42/obs-microphone,["asr_status",{"state":"stopped"}])js";
inline constexpr const char *kStopAck = R"js(43/obs-microphone,3[{"ok":true,"error":null}])js";
inline constexpr const char *kRefusedAck = R"js(43/obs-microphone,12[{"ok":false,"error":"forbidden"}])js";
inline constexpr const char *kPing = "2";
inline constexpr const char *kConnectError = R"js(44/closed,{"message":"refused"})js";
inline constexpr const char *kDisconnect = "41/obs-microphone,";

} // namespace frames
