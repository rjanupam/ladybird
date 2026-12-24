/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/LexicalPath.h>
#include <LibCore/Directory.h>
#include <LibCore/File.h>
#include <LibCore/StandardPaths.h>
#include <LibCore/System.h>
#include <LibFileSystem/FileSystem.h>
#include <LibTest/TestCase.h>
#include <LibWebView/ContainerRegistry.h>

using namespace WebView;

static ByteString config_directory(StringView name)
{
    auto directory = LexicalPath::join(Core::StandardPaths::tempfile_directory(), ByteString::formatted("test-container-registry-{}-{}", Core::System::getpid(), name)).string();
    if (FileSystem::exists(directory))
        MUST(FileSystem::remove(directory, FileSystem::RecursionMode::Allowed));
    MUST(Core::Directory::create(directory, Core::Directory::CreateDirectories::Yes));
    return directory;
}

static void write_registry_file(ByteString const& directory, StringView contents)
{
    auto file = MUST(Core::File::open(LexicalPath::join(directory, "Containers.json"sv).string(), Core::File::OpenMode::Write));
    MUST(file->write_until_depleted(contents.bytes()));
}

TEST_CASE(containers_outlive_the_registry)
{
    auto directory = config_directory("persist"sv);
    {
        auto registry = ContainerRegistry::create(directory);
        EXPECT(registry->containers().is_empty());
        auto work = MUST(registry->create_container("Work"sv, "red"sv, "briefcase"sv));
        auto home = MUST(registry->create_container("Home"sv, {}, {}));
        EXPECT_NE(work.id.value, home.id.value);
        MUST(registry->update_container(home.id, "House"sv, "green"sv, "fence"sv));
    }

    auto registry = ContainerRegistry::create(directory);
    EXPECT_EQ(registry->containers().size(), 2u);
    EXPECT_EQ(registry->containers()[0].name, "Work"sv);
    EXPECT_EQ(registry->containers()[0].color, "red"sv);
    EXPECT_EQ(registry->containers()[0].icon, "briefcase"sv);
    EXPECT_EQ(registry->containers()[1].name, "House"sv);
    EXPECT_EQ(registry->containers()[1].color, "green"sv);
    EXPECT_EQ(registry->containers()[1].icon, "fence"sv);
}

TEST_CASE(an_id_is_never_used_again)
{
    auto directory = config_directory("ids"sv);
    ContainerId removed;
    {
        auto registry = ContainerRegistry::create(directory);
        (void)MUST(registry->create_container("Kept"sv, {}, {}));
        removed = MUST(registry->create_container("Work"sv, {}, {})).id;
        MUST(registry->remove_container(removed));
        EXPECT(!registry->container(removed));
    }

    // NB: The container with the highest ID is gone from the file, so only the next ID kept there tells of it.
    auto registry = ContainerRegistry::create(directory);
    auto again = MUST(registry->create_container("Work"sv, {}, {}));
    EXPECT(again.id.value > removed.value);
}

TEST_CASE(a_site_has_at_most_one_container)
{
    auto directory = config_directory("sites"sv);
    ContainerId work;
    ContainerId home;
    {
        auto registry = ContainerRegistry::create(directory);
        work = MUST(registry->create_container("Work"sv, {}, {})).id;
        home = MUST(registry->create_container("Home"sv, {}, {})).id;
        MUST(registry->assign_site("a.example"sv, work));
        MUST(registry->assign_site("b.example"sv, work));
        MUST(registry->assign_site("b.example"sv, home));
        EXPECT(registry->assign_site({}, home).is_error());
        EXPECT(registry->assign_site("b.example"sv, ContainerId { .value = 9 }).is_error());
    }
    {
        auto registry = ContainerRegistry::create(directory);
        EXPECT(registry->container_of_site("a.example"sv) == work);
        EXPECT(registry->container_of_site("b.example"sv) == home);
        EXPECT(!registry->container_of_site("sub.a.example"sv).has_value());
        MUST(registry->assign_site("b.example"sv, {}));
        MUST(registry->remove_container(work));
    }
    auto registry = ContainerRegistry::create(directory);
    EXPECT(!registry->container_of_site("a.example"sv).has_value());
    EXPECT(!registry->container_of_site("b.example"sv).has_value());
}

TEST_CASE(a_site_can_include_its_subdomains)
{
    auto directory = config_directory("subdomains"sv);
    ContainerId work;
    ContainerId home;
    {
        auto registry = ContainerRegistry::create(directory);
        work = MUST(registry->create_container("Work"sv, {}, {})).id;
        home = MUST(registry->create_container("Home"sv, {}, {})).id;
        MUST(registry->assign_site("*.a.example"sv, work));
        MUST(registry->assign_site("own.a.example"sv, home));
    }
    // NB: A site that another covers is a site of its own, also when read back.
    auto registry = ContainerRegistry::create(directory);
    EXPECT(registry->container_of_site("a.example"sv) == work);
    EXPECT(registry->container_of_site("deep.sub.a.example"sv) == work);
    EXPECT(registry->container_of_site("own.a.example"sv) == home);
    EXPECT(!registry->container_of_site("nota.example"sv).has_value());
    MUST(registry->assign_site("own.a.example"sv, {}));
    EXPECT(registry->container_of_site("own.a.example"sv) == work);
}

TEST_CASE(damaged_entries_are_left_out)
{
    auto directory = config_directory("entries"sv);
    write_registry_file(directory, R"~~~({
        "next_id": 2,
        "containers": [
            7,
            { "id": 0, "name": "Zero" },
            { "id": 3 },
            { "id": 4, "name": "" },
            { "id": 5, "name": "Work", "sites": [7, "", "a.example", "a.example"] },
            { "id": 5, "name": "Twice" }
        ]
    })~~~"sv);
    auto registry = ContainerRegistry::create(directory);
    EXPECT_EQ(registry->containers().size(), 1u);
    EXPECT_EQ(registry->containers()[0].name, "Work"sv);
    EXPECT_EQ(registry->containers()[0].sites, (Vector<ByteString> { "a.example" }));
    EXPECT_EQ(MUST(registry->create_container("Next"sv, {}, {})).id.value, 6u);
}
