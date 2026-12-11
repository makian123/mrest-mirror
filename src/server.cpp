#include "server.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <glaze/core/opts.hpp>
#include <glaze/core/reflect.hpp>
#include <glaze/toml.hpp>
#include <glaze/toml/read.hpp>
#include <iterator>
#include <memory>
#include <print>
#include <ranges>
#include <string>

#include "asio/awaitable.hpp"
#include "asio/ip/address_v4.hpp"
#include "asio/ip/tcp.hpp"
#include "asio/use_awaitable.hpp"
#include "controller_manager.hpp"
#include "exceptions/bad_request.hpp"
#include "exceptions/not_found.hpp"
#include "request.hpp"
#include "tcp_connection.hpp"
#include "util/search.hpp"

namespace mrest {
Server::Server(asio::io_context &io_context, std::string_view configVal)
	: acceptor(io_context), controllers(configVal), configText{configVal} {
	this->context = &io_context;

	struct ServerConfWrapper {
		Server::Config server;
	};
	ServerConfWrapper wrapper;

	if (auto err = glz::read<glz::opts{.format = glz::TOML, .error_on_unknown_keys = false}>(
			wrapper, configVal);
		err) {
		std::println("Error reading toml: {}", glz::format_error(err, configVal));
		throw std::exception();
	}

	config = std::move(wrapper.server);

	if (!config.certPath.empty() && !config.keyPath.empty()) {
		sslCtx = std::move(asio::ssl::context(asio::ssl::context::tls_server));
		sslCtx->use_certificate_chain_file(config.certPath);
		sslCtx->use_private_key_file(config.keyPath, asio::ssl::context::pem);
	} else if (!config.certPath.empty() || !config.keyPath.empty()) {
		std::println("SSL configuration values for `certPath` or `keyPath` are not found");
		throw std::exception();
	}
}

void Server::Start() {
	asio::ip::tcp::endpoint endpoint{asio::ip::make_address_v4(config.ip), config.port};
	acceptor.open(endpoint.protocol());
	acceptor.set_option(asio::ip::tcp::acceptor::reuse_address(true));
	acceptor.bind(endpoint);
	acceptor.listen(asio::socket_base::max_listen_connections);

	DoAccept();
	std::println("Started server on port {}", config.port);
}
void Server::Stop() {
	std::println("Stopping server");
	isClosing.store(true);
	acceptor.cancel();
	for (auto &connection : connections) {
		connection.second->close();
	}
	connections.clear();
	isClosing.store(false);
}

void Server::DoAccept() {
	acceptor.async_accept([this](const auto &err, auto socket) {
		if (err) {
			return;
		}

		std::shared_ptr<TcpConnection> connection;
		if (sslCtx) {
			connection = TcpConnection::create(std::move(socket), *this, connections.size(), *sslCtx);
			if(!connection->handshake()){
				connection->close();
				DoAccept();
			}
		} else {
			connection = TcpConnection::create(std::move(socket), *this, connections.size());
		}
		const auto id = connections.size();
		connection->startReading();
		connections.insert({id, std::move(connection)});

		if (!isClosing.load()) {
			DoAccept();
		}
	});
}

void Server::Send(int connectionId, const char *data, std::size_t size) {
	auto it =
		std::find_if(connections.begin(), connections.end(),
					 [connectionId](const std::pair<int, std::shared_ptr<TcpConnection>> &conn) {
						 return conn.first == connectionId;
					 });

	if (it != connections.end()) {
		it->second->send(data, size);
	}
}
void Server::Send(int connectionId, const HttpResponse &response) {
	std::string stringified = response.Stringify();
	Send(connectionId, stringified.c_str(), stringified.size());
}
void Server::Disconnect(int connectionId) {
	std::erase_if(connections,
				  [connectionId](const std::pair<int, std::shared_ptr<TcpConnection>> &conn) {
					  return conn.first == connectionId;
				  });
}

std::optional<HttpSession *> Server::GetSessionByUUID(std::string_view sessionId) {
	auto it = std::find_if(sessions.begin(), sessions.end(),
						   [sessionId](const std::pair<int, HttpSession> &session) {
							   return session.second.GetId() == sessionId;
						   });

	return it != sessions.end() ? std::optional(&it->second) : std::nullopt;
}

asio::awaitable<void> Server::OnReceived(int connectionId, const std::vector<char> &data) {
	TcpConnection &conn = *connections.at(connectionId).get();
	std::string exceptionMsg;
	int errorCode{200};
	HttpSession *connSession{nullptr};
	if (sessions.contains(connectionId)) {
		connSession = &sessions.at(connectionId);
	}

	// Deal with multipart
	std::span<const char> requestView{data};
	HttpHeader header{requestView};
	std::size_t bodyLen = std::stoull(header.headers["content-length"]);
	auto bodyStart = util::SearchSubstring(requestView, "\r\n\r\n") + 4;
	auto bodyReceivedLen = std::distance(bodyStart, requestView.end());
	if (bodyReceivedLen < bodyLen) {
		conn.SetAppending(true);
		co_return;
	}
	conn.SetAppending(false);

	HttpRequest request{*connSession, header,
						requestView.subspan(std::distance(requestView.begin(), bodyStart))};

	// Check if session cookie exists
	bool appendSessionCookie{true};
	if (std::optional<const Cookie *> cookie =
			request.header.cookies.GetCookie(config.sessionCookieName)) {
		if (!connSession) {
			const Cookie *cookieVal = *cookie;
			auto gottenSession = GetSessionByUUID(cookieVal->value);
			if (gottenSession) {
				request.session = *gottenSession;
			}
		} else {
			appendSessionCookie = false;
		}
	}
	if (!request.session) {
		sessions.emplace(connectionId, HttpSession(connectionId, 3600));
		request.session = &sessions.at(connectionId);
	}

	if (!request.session) {
		exceptionMsg = "Session does not exist";
	}

	if (!preprocessors.Process(request)) {
		co_return;
	}

	if (request.header.method == "OPTIONS") {
		HttpResponse response;
		response.header.statusCode = "200 OK";
		response.session = request.session;
		cors.AppendToResponse(response);

		request.body.type = HttpRequest::BodyInfo::Type::PlainText;

		Send(connectionId, response);

		co_return;
	}

	auto sendError = [&](HttpResponse &&response) {
		response.body.type = HttpResponse::BodyInfo::Type::PlainText;
		if (appendSessionCookie) {
			Cookie sessionCookie{std::string{config.sessionCookieName},
								 std::string{request.session->GetId()}};
			sessionCookie.path = "/";

			response.header.cookies.AddCookie(std::move(sessionCookie));
		}

		Send(connectionId, response);
	};
	// Serve request
	if (request.session && filter.Filter(request)) {
		auto handler = controllers.GetPathHandler(request.header.method, request.header.path);

		try {
			if (!handler) {
				throw exception::NotFoundException();
			}

			auto value = co_await (*handler)(request);
			HttpHeader headers;
			headers.statusCode = "200 OK";

			HttpResponse response;
			response.header = headers;
			response.body = value;

			if (appendSessionCookie) {
				Cookie sessionCookie{std::string{config.sessionCookieName},
									 std::string{request.session->GetId()}};
				sessionCookie.path = "/";
				response.header.cookies.AddCookie(std::move(sessionCookie));
			}
			cors.AppendToResponse(response);

			Send(connectionId, response);

			co_return;
		} catch (const exception::NotFoundException &e) {
			sendError(HttpResponse::NotFound(e.what()));
			co_return;
		} catch (const std::exception &e) {
			exceptionMsg = e.what();
			std::println("Error serving {}: {}", request.header.path, e.what());

			sendError(HttpResponse::BadRequest(exceptionMsg));
			co_return;
		}
	}

	co_return;
}
}  // namespace mrest