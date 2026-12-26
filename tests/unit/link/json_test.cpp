#include "doctest.h"

#include "link/core/json.hpp"

#include <string>

using namespace jbl;

TEST_CASE("the values of an answer are found by their names, at their own depth")
{
	const std::string answer = R"(  {"a":"id", "inner":{"id":1}, "id" : 42 ,"ok":true,"list":[1,{"id":2}]})";
	CHECK(json_int(json_member(answer, "id")) == 42);
	CHECK(json_member(answer, "ok") == "true");
	CHECK(json_member(answer, "inner") == R"({"id":1})");
	CHECK(json_items(json_member(answer, "list")).size() == 2);
	CHECK(json_member(answer, "missing").empty());
	CHECK(json_member(answer, "i").empty());
	CHECK(json_string(json_member(answer, "a")) == "id");
	CHECK(json_string(json_member(answer, "id")).empty());
	CHECK(json_int(json_member(answer, "a")) == 0);
	CHECK(json_int("-1") == 0);
	CHECK(json_int("99999999999999999999999") == 0);
	for (const char *broken : {"", "null", "[1]", R"({"id":)", R"({"id":1} x)", R"({"id" 1})"}) {
		INFO(broken);
		CHECK(json_member(broken, "id").empty());
	}
}

TEST_CASE("a name with escapes is read as it was written")
{
	CHECK(json_string(R"("a\"b\\c\/d\n")") == "a\"b\\c/d\n");
	CHECK(json_string(R"("\u0041\u00e9\u0416\u20ac\ud83d\ude00")") ==
	      "A\xC3\xA9\xD0\x96\xE2\x82\xAC\xF0\x9F\x98\x80");
	CHECK(json_string(R"("Жук")") == "Жук");
	CHECK(json_string(R"("open)").empty());
}
