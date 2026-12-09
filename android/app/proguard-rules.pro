# Preserve JNI native method names and descriptors
-keepclasseswithmembernames,includedescriptorclasses class * {
    native <methods>;
}

# Preserve SDL Android Java glue
-keep class org.libsdl.app.** {
    *;
}

# Preserve application components referenced by reflection if needed.
# Add explicit rules for any Java classes/methods
# accessed by name from C++ JNI code.
