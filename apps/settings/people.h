// The accounts of this PC, the printers and the devices plugged in, as Windows lists them. Nothing is changed here
// but the default printer.
#pragma once
#include <optional>
#include <string>
#include <vector>

namespace wincpp::settings {

struct Person {
    std::wstring login, name; // what the account signs in with; the name it shows, often empty
    bool admin = false, disabled = false, self = false;
};
/// The local accounts: the one signed in first, then by name. Windows' own ones, which are off, are left out.
std::vector<Person> people();
/// The address of the Microsoft account this user is signed in with; empty for a local account.
std::wstring microsoft_account();

struct Printer {
    std::wstring name;
    bool chosen = false; // the default one
};
std::vector<Printer> printers();
unsigned long choose_printer(const std::wstring& name);

struct Plugged {
    std::wstring name, kind;
};
/// What is plugged in over USB, by the names the devices give themselves; hubs and the parts of a device are left out.
std::vector<Plugged> plugged_in();

} // namespace wincpp::settings
