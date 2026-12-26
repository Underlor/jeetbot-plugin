#include "link/core/view.hpp"

namespace jbl {

namespace {

Line refusal_text(ServerError error)
{
	switch (error) {
	case ServerError::SubscriptionRequired:
		return {"Refused.Subscription", Page::Plans};
	case ServerError::Disabled:
		return {"Refused.Disabled"};
	case ServerError::Busy:
	case ServerError::TakenOver:
		return {"Refused.Busy"};
	case ServerError::UpdateRequired:
		return {"Refused.UpdateRequired", Page::Download};
	case ServerError::Forbidden:
		return {"Link.NoChannel"};
	case ServerError::Invalid:
		return {"Refused.Invalid"};
	case ServerError::TokenInvalid: // those two are over by themselves and are never kept
	case ServerError::Restart:
	case ServerError::Unavailable:
	case ServerError::AsrUnavailable:
	case ServerError::UpstreamClosed:
	case ServerError::Unknown:
		break;
	}
	return {"Refused.Unavailable"};
}

} // namespace

Line status_text(const StatusFacts &f)
{
	switch (f.status) {
	case Status::NotLinked:
		return {"Status.NotLinked"};
	case Status::NoMicrophone:
		return {f.mic_lost ? "Status.LostMicrophone" : "Status.NoMicrophone"};
	case Status::ChooseMicrophone:
		return {"Status.ChooseMicrophone"};
	case Status::Refused:
		return refusal_text(f.refusal.value_or(ServerError::Unknown));
	case Status::NoConnection:
		if (f.insecure)
			return {"Status.Insecure"};
		return {f.unreachable ? "Status.NoConnection" : "Status.Connecting"};
	case Status::Off:
		return {"Status.Off"};
	case Status::Checking:
		return {"Status.Checking"};
	case Status::Listening:
		return {"Status.Listening"};
	case Status::Muted:
		return {"Status.Muted"};
	case Status::Waiting:
		break;
	}
	// R94: known before the stream, from renewing the sign-in
	return {f.insecure ? "Status.Insecure" : "Status.Waiting"};
}

const char *page_link_key(Page page)
{
	return page == Page::Plans ? "Page.Plans" : "Page.Download";
}

bool takes_sound(Status status)
{
	return status == Status::Listening || status == Status::Checking;
}

CheckButton check_button(bool live, bool listen, int64_t check_left_ms)
{
	return {!live, !live && listen, check_left_ms > 0};
}

int minutes_left(int64_t ms)
{
	return static_cast<int>((ms + 59999) / 60000);
}

std::string page_url(Page page, std::string_view site)
{
	const char *path = page == Page::Plans ? "/dashboard/subscription" : "/dashboard/widgets/subtitles";
	return std::string(site) + path;
}

bool site_page(std::string_view url)
{
	for (const std::string_view site : {"https://jeetbot.cc/", "https://jeetbot.app/"})
		if (url.substr(0, site.size()) == site)
			return true;
	return false;
}

} // namespace jbl
