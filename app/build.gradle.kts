plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.winceemu"
    compileSdk = 34

    defaultConfig {
        applicationId = "com.winceemu"
        minSdk = 26
        targetSdk = 34
        versionCode = 3
        versionName = "0.3.0-unicorn"

        externalNativeBuild {
            cmake {
                cppFlags += "-std=c++17 -O2 -Wall"
                // Set -DUSE_UNICORN=ON once third_party/unicorn is placed in app/src/main/cpp/
                arguments += listOf("-DUSE_UNICORN=OFF")
                abiFilters += listOf("arm64-v8a", "armeabi-v7a")
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.13.1")
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("com.google.android.material:material:1.12.0")
}
