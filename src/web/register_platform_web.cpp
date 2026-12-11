#include "../godot/register_types.hpp"
#include "web_binding_state.hpp"

#include <godot_cpp/core/class_db.hpp>

namespace godot {

void register_platform_classes() {
    ClassDB::register_class<WebBindingState>();
}

} // namespace godot
