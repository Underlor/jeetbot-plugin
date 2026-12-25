#include "doctest.h"

#include "codec_frames.hpp"
#include "link/core/sio.hpp"

#include <string>
#include <vector>

using namespace jbl;
using Type = Packet::Type;

namespace {
constexpr const char *kNamespace = "/obs-microphone";

Packet single(SioCodec &codec, std::string_view text, bool binary = false)
{
	const std::vector<Packet> out = codec.feed(text, binary);
	REQUIRE(out.size() == 1);
	return out[0];
}

Type type_of(std::string_view text)
{
	SioCodec codec(kNamespace);
	return single(codec, text).type;
}

std::string wrap(const std::string &json)
{
	return "42/obs-microphone,[\"e\"," + json + "]";
}
} // namespace

TEST_CASE("codec_corpus: R73 R99 every recorded frame of the server is read")
{
	SioCodec codec(kNamespace);
	Packet p = single(codec, frames::kOpen);
	CHECK(p.type == Type::Open);
	CHECK(p.data.find("\"pingInterval\":3000") != std::string::npos);
	CHECK(single(codec, frames::kConnect).type == Type::Connect);

	p = single(codec, frames::kAuthAck);
	CHECK(p.type == Type::Ack);
	CHECK(p.ack_id == 1);
	REQUIRE(p.args.size() == 1);
	CHECK(p.args[0] == R"({"ok":true,"channel":{"id":42,"name":"streamer"},"latest_version":"1.2.0"})");

	p = single(codec, frames::kListening);
	CHECK(p.type == Type::Event);
	CHECK(p.event == "asr_status");
	REQUIRE(p.args.size() == 1);
	CHECK(p.args[0] == R"({"state":"listening"})");

	CHECK(single(codec, frames::kStartAck).ack_id == 2);
	CHECK(single(codec, frames::kPartial).event == "asr_partial");
	p = single(codec, frames::kSegment);
	REQUIRE(p.args.size() == 1);
	CHECK(p.args[0] == frames::kSegmentText);
	CHECK(single(codec, frames::kSegmentFailed).event == "asr_segment_failed");
	CHECK(single(codec, frames::kTakenOver).args.at(0) == R"({"state":"error","error":"taken_over"})");
	CHECK(single(codec, frames::kStopped).event == "asr_status");
	CHECK(single(codec, frames::kStopAck).ack_id == 3);
	CHECK(single(codec, frames::kRefusedAck).ack_id == 12);
	CHECK(single(codec, frames::kPing).type == Type::Ping);
	CHECK(single(codec, "3").type == Type::Pong);
	CHECK(single(codec, frames::kDisconnect).type == Type::Disconnect);

	SioCodec other("/closed");
	p = single(other, frames::kConnectError);
	CHECK(p.type == Type::ConnectError);
	CHECK(p.data == R"({"message":"refused"})");
}

TEST_CASE("codec_corpus: an event with an unknown name is handed on")
{
	SioCodec codec(kNamespace);
	const Packet p = single(codec, frames::kUnknownName);
	CHECK(p.type == Type::Event);
	CHECK(p.event == "something_new");
	CHECK(p.args.at(0) == R"({"a":[1,-2500.0,true,false,null]})");
}

TEST_CASE("codec_corpus: a binary event is completed by its bytes")
{
	SioCodec codec(kNamespace);
	const std::string bytes(frames::kBytes, sizeof(frames::kBytes) - 1);
	CHECK(codec.feed(frames::kBytesHeader, false).empty());
	// the server's ping may arrive between the two halves
	CHECK(single(codec, "2").type == Type::Ping);
	const Packet p = single(codec, bytes, true);
	CHECK(p.type == Type::Event);
	CHECK(p.event == "with_bytes");
	CHECK(p.attachment == bytes);
}

TEST_CASE("codec_corpus: every cut of a recorded frame is refused")
{
	const char *all[] = {frames::kOpen,        frames::kConnect,     frames::kAuthAck,   frames::kListening,
			     frames::kStartAck,    frames::kPartial,     frames::kSegment,   frames::kSegmentFailed,
			     frames::kUnknownName, frames::kBytesHeader, frames::kTakenOver, frames::kStopped,
			     frames::kStopAck,     frames::kRefusedAck};
	for (const char *frame : all) {
		const std::string whole = frame;
		for (size_t len = 0; len < whole.size(); len++) {
			SioCodec codec(kNamespace);
			// a copy of exactly this length, so that a read past the end is seen by the sanitizer
			const std::vector<char> cut(whole.begin(), whole.begin() + std::ptrdiff_t(len));
			const std::vector<Packet> out = codec.feed(std::string_view(cut.data(), cut.size()), false);
			INFO(whole.substr(0, len));
			REQUIRE(out.size() == 1);
			CHECK(out[0].type == Type::Error);
		}
	}
}

TEST_CASE("codec_corpus: what the server does not send is refused")
{
	for (const char *text : {"",
				 "1",
				 "4",
				 "5",
				 "6",
				 "40",
				 "40/obs-microphone,",
				 "40/other,{}",
				 "40/obs-microphonex,{}",
				 "40/obs-microphonf,{}",
				 "42/tts-controller,[\"e\"]",
				 "41/obs-microphone,{}",
				 "45/obs-microphone,[\"e\"]",
				 "46/obs-microphone,[]",
				 "43/obs-microphone,[{}]",
				 "42/obs-microphone,[]",
				 "42/obs-microphone,[1]",
				 "42/obs-microphone,{\"a\":1}",
				 "42[\"asr_status\",{}]",
				 "0[]",
				 "probe"}) {
		INFO(text);
		CHECK(type_of(text) == Type::Error);
	}
}

TEST_CASE("codec_corpus: the attachment count must be one, and the bytes must follow")
{
	CHECK(type_of("452-/obs-microphone,[\"e\",{\"_placeholder\":true,\"num\":0}]") == Type::Error);
	CHECK(type_of("450-/obs-microphone,[\"e\"]") == Type::Error);
	CHECK(type_of("4511-/obs-microphone,[\"e\"]") == Type::Error);

	SioCodec codec(kNamespace);
	CHECK(single(codec, "data", true).type == Type::Error); // bytes nothing announced
	CHECK(codec.feed(frames::kBytesHeader, false).empty());
	CHECK(single(codec, frames::kStopped).type == Type::Error); // text where the bytes were due

	CHECK(codec.feed(frames::kBytesHeader, false).empty());
	codec.reset();
	CHECK(single(codec, frames::kStopped).type == Type::Event);
}

TEST_CASE("codec_corpus: the JSON must be well formed")
{
	for (const char *json :
	     {"{}", "[]", "\"a\\\"b\\u00e9\"", "-0.5e+3", "0", "[[1,2],{\"a\":{}}]", " { \"a\" : [ 1 , 2 ] } "}) {
		INFO(json);
		CHECK(type_of(wrap(json)) == Type::Event);
	}
	for (const char *json : {"", "{", "{]", "[1,]", "{\"a\"}", "{\"a\":1,}", "{a:1}", "01", "1.", "-", "1e", "tru",
				 "NaN", "\"a", "\"\\x\"", "\"\\u12\"", "\"\n\"", "1 2", "1],[2"}) {
		INFO(json);
		CHECK(type_of(wrap(json)) == Type::Error);
	}
}

TEST_CASE("codec_corpus: a huge or a deeply nested message is refused")
{
	CHECK(type_of(wrap("\"" + std::string(2 * 1024 * 1024, 'a') + "\"")) == Type::Error);
	CHECK(type_of(wrap(std::string(500000, '[') + std::string(500000, ']'))) == Type::Error);
	CHECK(type_of(wrap(std::string(20, '[') + std::string(20, ']'))) == Type::Event);

	SioCodec codec(kNamespace);
	CHECK(codec.feed(frames::kBytesHeader, false).empty());
	CHECK(single(codec, std::string(2 * 1024 * 1024, 'a'), true).type == Type::Error);
}

TEST_CASE("R73: what the client sends")
{
	SioCodec codec(kNamespace);
	CHECK(codec.encode_connect() == "40/obs-microphone,");
	CHECK(codec.encode_event("asr_start", R"({"sample_rate":16000})", 2) ==
	      R"(42/obs-microphone,2["asr_start",{"sample_rate":16000}])");
	CHECK(codec.encode_event("asr_stop", "{}") == R"(42/obs-microphone,["asr_stop",{}])");
	CHECK(codec.encode_binary_event("asr_audio") ==
	      R"(451-/obs-microphone,["asr_audio",{"_placeholder":true,"num":0}])");
	CHECK(SioCodec::kPong == "3");
}
