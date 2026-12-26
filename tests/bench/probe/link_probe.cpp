// usage: link_probe <access token> <url> [<second url>]
// With LATE_TOKEN=<n> the first n calls after a refusal find no token, as when a new one is on its way.
// The socket code of the «JeetBot» module without OBS, for test_link_socket.py. The "microphone" is a ring this program
// fills with 100 ms of sound ten times a second; every chunk carries its number, so the server can tell what arrived.
// Every event is one line on stdout. Commands on stdin:
//   mic on|off      start or stop filling the ring
//   ui on|off       keep telling the gate that audio may be sent, as the UI tick does, or stop
//   close-gate      close the gate at once
//   quit            stop the socket as OBS closing does, print how long it took, exit

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "link/core/backoff.hpp"
#include "link/net/curl_global.hpp"
#include "link/net/sio_client.hpp"
#include "shared/log.hpp"

const char jb_log_name[] = "link-probe";

namespace {

constexpr uint32_t kRate = 48000;

const char *name_of(jbl::LinkEvent::Kind kind)
{
	static const char *const names[] = {"connecting", "connect-failed", "connected", "signed-in", "listening",
					    "refused",    "lost",           "partial",   "segment"};
	return names[static_cast<int>(kind)];
}

void print(const jbl::LinkEvent &event, int host)
{
	std::printf("%s host=%d open=%d error=%d retry=%lld channel=%lld latest=%s text=%s\n", name_of(event.kind),
		    host, static_cast<int>(event.open), static_cast<int>(event.error),
		    static_cast<long long>(event.retry_ms), static_cast<long long>(event.channel_id),
		    event.latest_version.c_str(), event.text.c_str());
	std::fflush(stdout);
}

// Chunk n: every sample is (n % 1000 + 1) / 4096, which stays recognisable after resampling.
void fill(jbl::SpscRing &ring, const std::atomic<bool> &on, const std::atomic<bool> &quit)
{
	std::vector<float> chunk(kRate / 10);
	uint32_t n = 0;
	auto next = std::chrono::steady_clock::now();
	while (!quit) {
		next += std::chrono::milliseconds(100);
		std::this_thread::sleep_until(next);
		if (!on)
			continue;
		const float value = static_cast<float>(n++ % 1000 + 1) / 4096.0f;
		for (float &sample : chunk)
			sample = value;
		ring.push(chunk.data(), static_cast<uint32_t>(chunk.size()), false);
	}
}

void tick(jbl::SendFlag &flag, const std::atomic<bool> &ui, const std::atomic<bool> &quit)
{
	while (!quit) {
		if (ui)
			flag.set(true, flag.cuts());
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
	}
}

} // namespace

int main(int argc, char **argv)
{
	if (argc < 3) {
		std::fprintf(stderr, "usage: link_probe <access token> <url> [<second url>]\n");
		return 2;
	}
	const std::string token = argv[1];
	const std::vector<std::string> urls(argv + 2, argv + argc);
	jbl::Hosts hosts;
	jbl::SpscRing ring;
	jbl::SendFlag flag;
	std::atomic<bool> mic{false}, ui{true}, quit{false};
	flag.set(true, flag.cuts());
	std::printf("library %s\n", jbl::curl_library().c_str());

	jbl::LinkOwner owner;
	owner.url = [&] {
		return urls[static_cast<size_t>(hosts.index()) % urls.size()];
	};
	const char *late = std::getenv("LATE_TOKEN");
	int missing = late ? std::atoi(late) : 0;
	owner.token = [&](bool refused) {
		std::printf("token refused=%d\n", refused ? 1 : 0);
		if (refused && missing-- > 0)
			return std::string();
		return token;
	};
	owner.event = [&](const jbl::LinkEvent &event) {
		print(event, hosts.index());
		if (event.kind == jbl::LinkEvent::Kind::Connected)
			hosts.report(false);
		if (event.kind == jbl::LinkEvent::Kind::ConnectFailed)
			hosts.report(event.open != jbl::WsClient::Open::Http);
	};

	std::thread microphone(fill, std::ref(ring), std::cref(mic), std::cref(quit));
	std::thread interface(tick, std::ref(flag), std::cref(ui), std::cref(quit));
	{
		jbl::SioClient client({"7b0f5c1e-3a52-4a43-9d0e-1c6f2f2f8a11", "obs-link/0.0.0", kRate}, ring, flag,
				      owner);
		std::string line;
		while (std::getline(std::cin, line) && line != "quit") {
			if (line == "mic on" || line == "mic off") {
				mic = line == "mic on";
			} else if (line == "ui on" || line == "ui off") {
				ui = line == "ui on";
			} else if (line == "close-gate") {
				ui = false;
				flag.cut();
			}
		}
		const auto start = std::chrono::steady_clock::now();
		client.stop();
		const auto took =
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
		std::printf("stopped ms=%lld\n", static_cast<long long>(took.count()));
		std::fflush(stdout);
	}
	quit = true;
	microphone.join();
	interface.join();
	return 0;
}
