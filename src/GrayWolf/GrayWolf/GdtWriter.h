#pragma once

// The text of a Mod Tools GDT (Black Ops III's APE, World at War's and Black Ops' asset manager):
// a brace-wrapped list of entries, each `"name" ( "kind.gdf" )` and its quoted key/value lines,
// tab-indented. APE writes CRLF; a writer that has always written LF passes "\n".

#include <string>
#include <utility>
#include <vector>

namespace Gdt
{
    using Fields = std::vector<std::pair<std::string, std::string>>;

    // Value, its numbers finite (FiniteNumber.h): a value of numbers alone with a NaN or an infinity among
    // them gets a 0 in its place
    std::string Finite(const std::string& Value);
    // One entry, its fields in the order given, their numbers finite
    std::string Entry(const std::string& Name, const std::string& Gdf, const Fields& Values, const char* Eol = "\r\n");
    // A .gdt file of entries
    std::string Document(const std::vector<std::string>& Entries, const char* Eol = "\r\n");
    // A file path as a GDT value names it: each separator ('/' or '\') as the escaped "\\" the
    // Mod Tools write
    std::string Path(const std::string& File);
}
