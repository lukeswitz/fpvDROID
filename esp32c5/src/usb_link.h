#pragma once
#include <cstddef>

#include "shared/wire.h"

namespace c5::usb {

bool send(wire::Type type, const void *payload, size_t size);
void say(const char *format, ...) __attribute__((format(printf, 1, 2)));
void push();
bool idle();
const char *command();

}  // namespace c5::usb
