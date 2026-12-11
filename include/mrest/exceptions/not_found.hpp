#pragma once

#include <exception>
#include <string>
#include <string_view>

namespace mrest {
namespace exception {
struct NotFoundException : std::exception {
   public:
   NotFoundException(std::string_view msg = "") : message{msg} {}
	~NotFoundException() = default;

	virtual const char *what() const noexcept { return message.c_str(); }

   private:
	std::string message;
};
}  // namespace exception
}  // namespace mrest