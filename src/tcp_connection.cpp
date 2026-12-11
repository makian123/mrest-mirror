#include "tcp_connection.hpp"

#include <exception>
#include <iostream>
#include <mutex>
#include <ostream>
#include <print>

#include "asio/awaitable.hpp"
#include "asio/buffers_iterator.hpp"
#include "asio/co_spawn.hpp"
#include "asio/detached.hpp"
#include "asio/ssl/context.hpp"
#include "asio/ssl/stream_base.hpp"
#include "asio/system_error.hpp"
#include "asio/use_awaitable.hpp"
#include "observer.hpp"

namespace mrest {
TcpConnection::TcpConnection(asio::ip::tcp::socket &&sock, Observer &observer, int id)
	: socket{std::in_place_type<RegularSocket>, std::move(sock)},
	  observer{observer},
	  id{id},
	  ready{true} {}
TcpConnection::TcpConnection(asio::ip::tcp::socket &&socket, Observer &observer, int id,
							 asio::ssl::context &ctx)
	: socket{std::in_place_type<SSLSocket>,
			 asio::ssl::stream<asio::ip::tcp::socket>{std::move(socket), ctx}},
	  observer{observer},
	  id{id} {}
std::shared_ptr<TcpConnection> TcpConnection::create(asio::ip::tcp::socket &&socket,
													 Observer &observer, int id) {
	return std::shared_ptr<TcpConnection>(new TcpConnection(std::move(socket), observer, id));
}
std::shared_ptr<TcpConnection> TcpConnection::create(asio::ip::tcp::socket &&socket,
													 Observer &observer, int id,
													 asio::ssl::context &ctx) {
	return std::shared_ptr<TcpConnection>(new TcpConnection(std::move(socket), observer, id, ctx));
}

void TcpConnection::startReading() {
	if (isReading) return;

	isReading = true;
	auto self = shared_from_this();
	co_spawn(*observer.context, [self]() { return self->doRead(); }, asio::detached);
}
void TcpConnection::send(const char *data, size_t size) {
	std::lock_guard guard{writeMut};

	std::ostream outBuff(&writeBuf);
	outBuff.write(data, size);

	if (!isWriting) {
		doWrite();
	}
}
void TcpConnection::close() {
	std::visit(
		[](auto &sock) {
			asio::error_code ec;

			sock.lowest_layer().cancel(ec);
			sock.lowest_layer().close(ec);
		},
		socket);
}

asio::awaitable<void> TcpConnection::doRead() {
	while (true) {
		std::size_t bytesTransferred = co_await std::visit(
			[this](auto &sock) {
				return sock.async_read_some(readBuf.prepare(1024), asio::use_awaitable);
			},
			socket);
		readBuf.commit(bytesTransferred);

		auto buffBegin = asio::buffers_begin(readBuf.data());
		buffer.insert(buffer.end(), buffBegin, buffBegin + bytesTransferred);

		co_await observer.OnReceived(id, buffer);

		if (!keepAppending) {
			buffer.clear();
		}

		readBuf.consume(bytesTransferred);
	}
	co_return;
}
bool TcpConnection::handshake() {
	if (auto *ssl = std::get_if<SSLSocket>(&socket)) {
		try {
			ssl->handshake(asio::ssl::stream_base::server);
			ready = true;
		} catch (asio::system_error &err) {
			std::println("Socket error: {}", err.what());
			return false;
		}
	}
	return true;
}
void TcpConnection::doWrite() {
	isWriting = true;

	auto self{shared_from_this()};
	std::visit(

		[this, self](auto &sock) {
			sock.async_write_some(writeBuf.data(), [this, self](const auto &err, auto bytesSent) {
				if (err) {
					return close();
				}

				std::lock_guard guard{writeMut};
				writeBuf.consume(bytesSent);
				if (writeBuf.size() == 0) {
					isWriting = false;
					return;
				}

				doWrite();
			});
		},
		socket);
}
}  // namespace mrest