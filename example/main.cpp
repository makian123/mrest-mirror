#include <annotations/controller.hpp>
#include <annotations/request.hpp>
#include <asio.hpp>
#include <glaze/core/opts.hpp>
#include <glaze/core/read.hpp>
#include <glaze/json/write.hpp>
#include <glaze/toml/read.hpp>
#include <nlohmann/json_fwd.hpp>
#include <print>
#include <toml++/toml.hpp>

#include "asio/awaitable.hpp"
#include "asio/io_context.hpp"
#include "cookie.hpp"
#include "exceptions/bad_request.hpp"
#include "request.hpp"
#include "server.hpp"

struct TmpStruct {
	int val1 = 123;
	int val2 = 1515;
	std::string val3 = "asd";
};

struct AuthRequestDto {
	std::string username;
	std::string password;
};
using namespace mrest::annotation;
using namespace mrest::exception;
class[[= RestController("/public")]] Controller {
	std::unordered_map<std::string, std::string> users;

   public:
	struct Conf {
		int value;
		std::string valueStr;
	};
	[[= Configuration("testSection")]] Conf config;

	Controller() = default;

	[[= GetRequest("/info")]] asio::awaitable<std::string> UserInfo(
		[[= RequestParam("username")]] std::string username,
		[[= RequestCookies]] const mrest::CookieContainer &cookies) const {
		if (auto cookie = cookies.GetCookie("token"); cookie) {
			std::println("Token: {}", (*cookie)->value);
		} else {
			throw BadRequestException("No token cookie");
		}

		if (!users.contains(username)) {
			throw BadRequestException("User not found");
		}

		co_return users.at(username);
	}
	[[= GetRequest("/info/{username}")]] asio::awaitable<std::string> PathUserInfo(
		[[= RequestBody]] const AuthRequestDto &body,
		[[= PathVariable()]] const std::string &username,
		[[= RequestParam()]] const std::string &token) const {
		if (!users.contains(username)) {
			throw BadRequestException("User not found");
		}
		if (token.empty()) {
			throw BadRequestException("Not authorized");
		}

		std::string bodyJson;
		auto ignored = glz::write_json(body, bodyJson);
		std::println("Body: {}", bodyJson);
		std::println("Token: {}", token);
		co_return users.at(username);
	}

	[[= PostRequest("/login")]] asio::awaitable<TmpStruct> TestRequest(
		[[= RequestBody]] const AuthRequestDto &request,
		[[= RequestSession]] const mrest::HttpSession &session) {
		std::println("Session id: {}", session.GetId());
		auto userIt = std::find_if(users.begin(), users.end(),
								   [&request](const std::pair<std::string, std::string> &usrInfo) {
									   return usrInfo.first == request.username &&
											  usrInfo.second == request.password;
								   });

		if (userIt == users.end()) {
			throw BadRequestException("Bad credentials");
		}

		co_return TmpStruct{};
	}
	[[= PostRequest("/register")]] asio::awaitable<void> RegisterHandler([[=
		RequestBody]] const AuthRequestDto &request) {
		if (users.contains(request.username)) {
			throw BadRequestException("User exists");
		}

		users.emplace(request.username, request.password);
		std::println("Config value: {}, {}", config.value, config.valueStr);
		co_return;
	}

	[[= PostRequest("/multipart-test")]] asio::awaitable<mrest::Resource> FileTest(
		[[= RequestPart("dataParam")]] const mrest::Resource &param) {
		for (auto ch : param.data) {
			std::print("{}", ch);
		}
		std::println();

		co_return param;
	}
};

constexpr const char confData[] = {
#embed "configuration.toml"
};

struct TestConfig {
	int value;
	std::string valueStr;
};

int main() {
	asio::io_context io_context;
	// Prefer to read data comptime instead of runtime
	// to prevent bad actors modifying it
	mrest::Server serv{io_context, {confData, sizeof(confData)}};

	// Config values under [testSection]
	TestConfig conf = serv.GetConfig<TestConfig, "testSection">();
	std::println("TestConfig: {}, {}", conf.value, conf.valueStr);

	serv.AddFilter([](mrest::HttpRequest &request) {
		if (request.header.path.starts_with("/api")) {
			return false;
		}

		return true;
	});

	serv.controllers.AddController<Controller>();

	serv.Start();
	io_context.run();
	return 0;
}