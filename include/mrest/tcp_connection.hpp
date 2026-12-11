#pragma once

#include <unistd.h>

#include <memory>
#include <mutex>
#include <variant>

#include "asio/awaitable.hpp"
#include "asio/ip/tcp.hpp"
#include "asio/ssl.hpp"
#include "asio/ssl/context.hpp"
#include "asio/streambuf.hpp"
#include "observer.hpp"

namespace mrest {
class TcpConnection : public std::enable_shared_from_this<TcpConnection> {
	using RegularSocket = asio::ip::tcp::socket;
	using SSLSocket = asio::ssl::stream<asio::ip::tcp::socket>;
	std::variant<RegularSocket, SSLSocket> socket;

	asio::streambuf readBuf{};
	asio::streambuf writeBuf{};
	std::vector<char> buffer;
	bool keepAppending;
	int id;
	std::mutex writeMut{};
	bool isReading{false}, isWriting{false}, ready{false};
	Observer &observer;

	TcpConnection(asio::ip::tcp::socket &&socket, Observer &observer, int id);
	TcpConnection(asio::ip::tcp::socket &&socket, Observer &observer, int id,
				  asio::ssl::context &ctx);

	asio::awaitable<void> doRead();
	void doWrite();

   public:
	~TcpConnection() { close(); }
	static std::shared_ptr<TcpConnection> create(asio::ip::tcp::socket &&socket, Observer &observer,
												 int id = 0);
	static std::shared_ptr<TcpConnection> create(asio::ip::tcp::socket &&socket, Observer &observer,
												 int id, asio::ssl::context &ctx);

	void startReading();
	void send(const char *data, size_t size);
	void close();
	bool handshake();

	void SetAppending(bool keepAppending) { this->keepAppending = keepAppending; }
};
}  // namespace mrest