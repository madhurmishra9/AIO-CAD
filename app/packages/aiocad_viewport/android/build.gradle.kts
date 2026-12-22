// SPDX-License-Identifier: GPL-3.0-or-later
group = "io.github.madhurmishra9.aiocad.viewport"
version = "1.0-SNAPSHOT"

buildscript {
    val kotlinVersion = "2.4.20"
    repositories {
        google()
        mavenCentral()
    }

    dependencies {
        classpath("com.android.tools.build:gradle:9.3.1")
        classpath("org.jetbrains.kotlin:kotlin-gradle-plugin:$kotlinVersion")
    }
}

allprojects {
    repositories {
        google()
        mavenCentral()
    }
}

plugins {
    id("com.android.library")
}

// ADR-010: arm64 devices + x86_64 emulators/Chromebooks. No 32-bit. `flutter build apk
// --target-platform ...` passes the ABIs it wants as -Ptarget-platform; build only those, so a
// single-ABI build doesn't need OCCT for the other one.
val supportedAbis = mapOf("android-arm64" to "arm64-v8a", "android-x64" to "x86_64")
val nativeAbis: List<String> = (findProperty("target-platform") as String?)
    ?.split(",")
    ?.mapNotNull { supportedAbis[it.trim()] }
    ?.takeIf { it.isNotEmpty() }
    ?: supportedAbis.values.toList()

android {
    namespace = "io.github.madhurmishra9.aiocad.viewport"

    compileSdk = 36

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    sourceSets {
        getByName("main") {
            java.srcDirs("src/main/kotlin")
        }
    }

    // Keep in sync with third_party/versions.env (ANDROID_NDK_VERSION, ANDROID_MIN_SDK).
    ndkVersion = "30.0.16248370"

    defaultConfig {
        minSdk = 26
        consumerProguardFiles("consumer-rules.pro")
        ndk {
            abiFilters += nativeAbis
        }
        externalNativeBuild {
            cmake {
                arguments += listOf("-DANDROID_STL=c++_shared", "-DANDROID_PLATFORM=android-26")
                targets += listOf("aiocad_viewport_jni", "aiocad_core")
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

}

kotlin {
    compilerOptions {
        jvmTarget = org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17
    }
}


