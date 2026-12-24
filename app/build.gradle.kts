plugins {
    id("com.android.application")
}

android {
    namespace = "com.octopath0.mali"
    compileSdk = 35
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "com.octopath0.mali"
        minSdk = 30
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"

        ndk {
            abiFilters.add("arm64-v8a")
        }

        buildConfigField("String", "TITLE_ID", "\"01005270232F2000\"")
        buildConfigField("String", "ENGINE_VERSION", "\"Unreal Engine 5.4.2\"")
        buildConfigField("String", "GAME_NAME", "\"Octopath Traveler 0\"")

        externalNativeBuild {
            cmake {
                arguments(
                    "-DANDROID_STL=c++_shared",
                    "-DANDROID_ARM_NEON=ON",
                    "-DANDROID_PLATFORM=android-30",
                    "-DCMAKE_BUILD_TYPE=Release",
                    "-DTARGET_TITLE_ID=01005270232F2000"
                )
                cppFlags(
                    "-std=c++20",
                    "-O3",
                    "-fvisibility=hidden",
                    "-fno-exceptions",
                    "-fno-rtti",
                    "-march=armv8.2-a+simd+fp16",
                    "-Wall",
                    "-Wextra",
                    "-Wno-unused-parameter"
                )
                targets("nnsdk", "main")
            }
        }
    }

    buildFeatures {
        buildConfig = true
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            isShrinkResources = false
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
            externalNativeBuild {
                cmake {
                    cppFlags("-O3", "-DNDEBUG")
                }
            }
        }
        debug {
            isDebuggable = true
            isJniDebuggable = true
            externalNativeBuild {
                cmake {
                    arguments("-DCMAKE_BUILD_TYPE=RelWithDebInfo")
                    cppFlags("-O2", "-DOCTOPATH0_DEBUG=1")
                }
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../CMakeLists.txt")
            version = "3.22.1"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging {
        jniLibs {
            useLegacyPackaging = true
            keepDebugSymbols += listOf("**/libmain.so", "**/libnnsdk.so")
        }
    }
}

dependencies {
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("com.google.android.material:material:1.12.0")
    implementation("androidx.annotation:annotation:1.9.1")
}
