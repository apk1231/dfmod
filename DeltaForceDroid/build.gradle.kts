// 模块根 = DeltaForceDroid/，直接产出 libdfmod.so（注入用，不是独立 App）
plugins {
    id("com.android.library") version "8.5.2"
}

android {
    namespace = "com.dfmod"
    compileSdk = 34
    ndkVersion = "26.3.11579264"

    defaultConfig {
        minSdk = 26

        ndk {
            // 三角洲行动安卓端只有 arm64 包
            abiFilters += listOf("arm64-v8a")
        }

        externalNativeBuild {
            cmake {
                cppFlags += listOf(
                    "-O2",
                    "-DDF_PKG=\\\"com.proxima.dfc\\\"",
                    "-DDF_MAIN_SO=\\\"libUE4.so\\\""
                )
                arguments += listOf(
                    "-DANDROID_STL=none",
                    "-DCMAKE_BUILD_TYPE=Release"
                )
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("CMakeLists.txt")
            version = "3.22.1"
        }
    }

    packaging {
        jniLibs {
            // 不压缩 so：mmap 直接映射，加载后可 unlink 源文件
            useLegacyPackaging = false
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            proguardFiles("consumer-rules.pro")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

dependencies {}