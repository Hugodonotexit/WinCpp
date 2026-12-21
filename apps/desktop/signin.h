// What Explorer starts for the user at a sign-in, for a session in which Explorer is not the shell: the `Run` and
// `RunOnce` lists and the Startup folders. The rules are in deskcore.h; this is the part that asks Windows.
#pragma once
#include <vector>

#include "deskcore.h"

namespace wincpp::desktop {

struct SigninProgram {
    enum Kind { once, command, file } kind = command; // a `RunOnce` line, a `Run` line, a file of a Startup folder
    StartEntry entry;
};
/// What start_signin_programs would start now, in its order. Changes nothing.
std::vector<SigninProgram> signin_programs();
/// Starts every program of the lists that Task Manager's Startup page has not switched off, one after the other,
/// each apart from this process. A program that does not start is passed over without a message, as Explorer
/// does. Not started here: the entries of the machine-wide `RunOnce` list, which only an administrator may take
/// off it, a program that asks for administrator rights, and the startup tasks of Store apps.
void start_signin_programs();

} // namespace wincpp::desktop
