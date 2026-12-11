#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>

#include "asio/awaitable.hpp"
#include "asio/io_context.hpp"
#include "asio/ip/tcp.hpp"
#include "asio/ssl/context.hpp"
#include "controller_manager.hpp"
#include "cors.hpp"
#include "observer.hpp"
#include "request.hpp"
#include "request_interceptor.hpp"
#include "tcp_connection.hpp"
#include "util/reflection.hpp"

namespace mrest {
class Server : public Observer {
   public:
	Cors cors;

	struct Config {
		constexpr static std::uint64_t OneHourDuration = 60 * 60;  // 60 secs * 60 min
		std::string ip;
		std::uint16_t port;
		std::uint64_t sessionDuration{OneHourDuration};
		std::string sessionCookieName = "sessionID";
		std::string keyPath;
		std::string certPath;
	};

	ControllerManager controllers;

	Server(asio::io_context &io_context, std::string_view config);
	~Server() { Stop(); }

	void AddFilter(FilterChain::FilterMethod method) { filter.AddBack(method); }
	void AddPreprocessor(Preprocessors::PreHandler handler) { preprocessors.AddBack(handler); }

	void Start();
	void Stop();

	void Send(int connectionId, const HttpResponse &response);
	void Send(int connectionId, const char *data, std::size_t size);
	void Disconnect(int connectionId);

	asio::awaitable<void> OnReceived(int connectionId, const std::vector<char> &data) override;

	template <typename T, util::StringLiteral Name>
	T GetConfig() const {
		struct ConfigWrapper;
		consteval {
			define_aggregate(^^ConfigWrapper,
							 {
								 data_member_spec(^^T, {
														   .name = Name.text})});
		}
		
		ConfigWrapper wrapper;

		if (auto err = glz::read<glz::opts{.format = glz::TOML, .error_on_unknown_keys = false}>(
				wrapper, configText);
			err) {
			std::println("Error reading toml: {}", glz::format_error(err, configText));
			throw std::exception();
		}

		return wrapper.[:nonstatic_data_members_of(^^ConfigWrapper,
												   std::meta::access_context::current())[0]:];
	}

   private:
	FilterChain filter;
	Preprocessors preprocessors;
	asio::ip::tcp::acceptor acceptor;
	std::optional<asio::ssl::context> sslCtx;

	std::unordered_map<int, std::shared_ptr<TcpConnection>> connections;
	std::unordered_map<int, HttpSession> sessions;

	std::atomic_bool isClosing{false};

	Config config;
	std::string_view configText;

	void DoAccept();

	std::optional<HttpSession *> GetSessionByUUID(std::string_view sessionId);
};
}  // namespace mrest