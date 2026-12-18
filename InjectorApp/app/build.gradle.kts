plugins {
    id("com.android.application")
}

android {
    namespace = "com.dfmod.injector"
    compileSdk = 34

    defaultConfig {
        applicationId = "com.dfmod.injector"
        minSdk = 26          // Android 8.0：PackageInstaller + SAF 都够用
        targetSdk = 34
        versionCode = 1
        versionName = "1.0"
    }

    sourceSets {
        getByName("main") {
            // 模块工程的 out 目录直接当 assets：libdfmod.so 自动打进 APK
            assets.srcDir("$rootDir/../DeltaForceDroid/out")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging {
        jniLibs.useLegacyPackaging = false
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }
}

dependencies {
    // 零第三方依赖：文件注入走 su shell + 自实现 ELF 补丁，不引任何库
}
