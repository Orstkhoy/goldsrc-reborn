plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.goldsrcreborn.app"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.goldsrcreborn.app"
        minSdk = 26 // Vulkan 1.1+ baseline
        targetSdk = 35
        versionCode = 47
        versionName = "0.10.0.2"

        ndk {
            abiFilters += listOf("arm64-v8a")
        }

        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++20")
                arguments += listOf("-DGSR_ENABLE_VULKAN=ON")
                targets += listOf("goldsrc_reborn_android")
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }

    externalNativeBuild {
        cmake {
            path = file("../../../CMakeLists.txt")
        }
    }
}
