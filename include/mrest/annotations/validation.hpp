#pragma once

#include <concepts>
#include <type_traits>

namespace mrest {
namespace annotation {
struct NotNull {};
/**
* std::optional -> not empty
* std::string -> doesn't satisfy the .empty()
*/
struct NotEmpty {};
struct Positive {};
struct NonNegative {};

template <auto MIN, auto MAX>
requires (
	std::same_as<decltype(MIN), decltype(MAX)> &&
	std::is_fundamental_v<decltype(MIN)> && 
	(MIN < MAX)
)
struct InRange {
	using Type = decltype(MIN);
	static constexpr Type min = MIN;
	static constexpr Type max = MAX;
};
}  // namespace annotation
}  // namespace mrest