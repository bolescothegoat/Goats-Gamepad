#include "Config.h"
#include "Core.h"
#include "Menu.h"

namespace
{
	void InitLogging()
	{
		auto path = logger::log_directory();
		if (!path) return;
		*path /= "GoatsGamepad.log"sv;
		auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(path->string(), true);
		auto log = std::make_shared<spdlog::logger>("global log"s, std::move(sink));
		log->set_level(spdlog::level::info);
		log->flush_on(spdlog::level::info);
		spdlog::set_default_logger(std::move(log));
		spdlog::set_pattern("[%Y-%m-%d %T.%e] [%l] %v"s);
	}

	void OnMessage(SKSE::MessagingInterface::Message* msg)
	{
		switch (msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			GG::LoadConfig();
			GG::Core::Install();
			GG::Menu::Register();
			break;
		case SKSE::MessagingInterface::kPostLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			GG::Core::OnLoad();
			break;
		default:
			break;
		}
	}
}

extern "C" __declspec(dllexport) constinit SKSE::PluginVersionData SKSEPlugin_Version = []() {
	SKSE::PluginVersionData v{};
	v.PluginVersion({ 1, 1, 2, 0 });
	v.PluginName("GoatsGamepad");
	v.AuthorName("Bolescothegoat");
	v.UsesAddressLibrary();
	v.UsesNoStructs();
	return v;
}();

extern "C" __declspec(dllexport) bool SKSEPlugin_Query(const SKSE::QueryInterface*, SKSE::PluginInfo* a_info)
{
	a_info->infoVersion = SKSE::PluginInfo::kVersion;
	a_info->name = "GoatsGamepad";
	a_info->version = REL::Version(1, 1, 2, 0).pack();
	return true;
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	InitLogging();
	SKSE::Init(a_skse);
	SKSE::AllocTrampoline(64);
	logger::info("Goat's Gamepad 1.1.2 loaded, runtime {}", REL::Module::get().version().string());
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
