import org.gradle.internal.os.OperatingSystem

plugins {
    base
    id("me.modmuss50.mod-publish-plugin") version "2.2.0"
}

val modId = property("mod.id").toString()
val modVersion = property("mod.version").toString()
val modProperties = mapOf(
    "mod_id" to modId,
    "mod_name" to property("mod.name").toString(),
    "mod_version" to modVersion,
    "mod_description" to property("mod.description").toString(),
    "resowolution_version" to property("resowolution.version").toString(),
)
version = modVersion

val nativeSource = layout.projectDirectory.dir("native")
val nativeBuild = layout.projectDirectory.dir("native/build/release")
val nativeLibrary = nativeBuild.file("natives/windows-x64/resowolution_dlss.dll")
val nvidiaLicense = layout.projectDirectory.file("native/build/sdk/dlss/LICENSE.txt")
val onWindows = OperatingSystem.current().isWindows

val configureNative = tasks.register<Exec>("configureNative") {
    onlyIf("the add-on only builds on Windows") { onWindows }
    // Always passed, even empty, so an override from an earlier build doesn't stick in the CMake cache.
    val pluginHeader = providers.gradleProperty("pluginHeader").map { file(it).absolutePath }.getOrElse("")
    commandLine(
        "cmake", "-S", nativeSource.asFile.path, "-B", nativeBuild.asFile.path, "-A", "x64",
        "-DRWN_PLUGIN_HEADER=$pluginHeader",
    )
}

val buildNative = tasks.register<Exec>("buildNative") {
    dependsOn(configureNative)
    onlyIf("the add-on only builds on Windows") { onWindows }
    commandLine("cmake", "--build", nativeBuild.asFile.path, "--config", "Release", "--parallel")
}

val processResources = tasks.register<Copy>("processResources") {
    inputs.properties(modProperties)
    from("src/main/resources")
    filesMatching("fabric.mod.json") { expand(modProperties) }
    into(layout.buildDirectory.dir("resources"))
}

val jar = tasks.register<Zip>("jar") {
    dependsOn(buildNative)
    archiveBaseName.set(modId)
    archiveExtension.set("jar")
    destinationDirectory.set(layout.buildDirectory.dir("libs"))

    from(processResources)
    from(nativeLibrary) { into("natives/windows-x64") }
    from("LICENSE.md")
    from(nvidiaLicense) { rename { "NVIDIA-DLSS-LICENSE.txt" } }

    doFirst {
        check(nativeLibrary.asFile.isFile) { "Missing ${nativeLibrary.asFile}. Build the add-on on Windows first." }
        check(nvidiaLicense.asFile.isFile) { "Missing ${nvidiaLicense.asFile}. Configure the native build first." }
    }
}

tasks.assemble {
    dependsOn(jar)
}

val modrinthId = findProperty("publish.modrinth")?.toString()?.takeIf { it.isNotBlank() }
val modrinthToken = findProperty("modrinth.token")?.toString()?.takeIf { it.isNotBlank() }
val curseforgeId = findProperty("publish.curseforge")?.toString()?.takeIf { it.isNotBlank() }
val curseforgeToken = findProperty("curseforge.token")?.toString()?.takeIf { it.isNotBlank() }
val publishVersions = property("publish.minecraft").toString().split(",").map { it.trim() }

fun changelogSection(): String {
    val lines = file("CHANGELOG.md").readLines()
    val start = lines.indexOfFirst { it.startsWith("## [$modVersion]") }
    check(start >= 0) { "CHANGELOG.md has no `## [$modVersion]` section." }
    val end = (start + 1 until lines.size).firstOrNull { lines[it].startsWith("## ") } ?: lines.size
    return lines.subList(start + 1, end).joinToString("\n").trim()
}

publishMods {
    file = jar.flatMap { it.archiveFile }
    displayName = modVersion
    version = "v$modVersion"
    changelog = providers.provider { changelogSection() }
    type = when {
        "beta" in modVersion -> BETA
        "alpha" in modVersion -> ALPHA
        else -> STABLE
    }
    modLoaders.add("fabric")
    dryRun = modrinthId == null || modrinthToken == null || curseforgeId == null || curseforgeToken == null

    modrinth {
        projectId = modrinthId.orEmpty()
        accessToken = modrinthToken.orEmpty()
        minecraftVersions.addAll(publishVersions)
        requires("resowolution")
    }

    curseforge {
        projectId = curseforgeId.orEmpty()
        accessToken = curseforgeToken.orEmpty()
        minecraftVersions.addAll(publishVersions)
        client = true
        requires("resowolution")
    }
}
