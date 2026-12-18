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

val vaModule = findProject(":va")

dependencies {
    // 免重装注入：VA 虚拟引擎（CI clone 到 va/ 后自动挂上）
    if (vaModule != null) {
        implementation(project(":va"))
    }
    // Android 12+ 隐藏 API 豁免（VA 引擎需要框架内部方法）
    implementation("org.lsposed.hiddenapibypass:hiddenapibypass:4.3")
}
