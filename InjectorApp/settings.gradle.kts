pluginManagement {
    repositories {
        google()
        mavenCentral()
        gradlePluginPortal()
    }
}

dependencyResolutionManagement {
    repositoriesMode.set(RepositoriesMode.PREFER_SETTINGS)
    repositories {
        google()
        mavenCentral()
    }
}

rootProject.name = "DFModInjector"
include(":app")

// 主模式是文件注入（su 写游戏 lib 目录），不再需要 VA 虚拟引擎。
