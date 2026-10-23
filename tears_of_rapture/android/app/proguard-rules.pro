# Release builds shrink code with R8. Some plugins call their Java/Kotlin side
# through JNI (shared_preferences_android 2.5+): R8 cannot see those calls and
# removes the methods -> NoSuchMethodError at run time. Keep them.
-keep class io.flutter.plugins.sharedpreferences.** { *; }
-keep class com.github.dart_lang.jni.** { *; }
-keep class com.it_nomads.fluttersecurestorage.** { *; }
# JNI finds methods by their full signature, Kotlin suspend functions included:
# the coroutine types in those signatures must keep their names.
-keep class kotlin.coroutines.** { *; }
-keep class kotlin.jvm.functions.** { *; }
-keep class kotlinx.coroutines.** { *; }
