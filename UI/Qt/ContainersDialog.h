/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Optional.h>
#include <AK/StringView.h>
#include <AK/Types.h>
#include <AK/kmalloc.h>
#include <LibURL/URL.h>

#include <QDialog>
#include <QIcon>

class QListWidget;
class QMenu;
class QPushButton;

namespace Ladybird {

// A swatch of a container's colour, for menus, the tab bar and this dialog.
QIcon container_icon(StringView color_name);

enum class IncludeNoContainer {
    No,
    Yes,
};

// A menu of the containers to open something in, which it lists afresh each time it opens, with a way to manage them
// at its end.
QMenu* create_containers_menu(QString const& title, QWidget* parent, IncludeNoContainer, Function<void(Optional<u32>)> on_pick);

// A menu of the containers that the site of a page can always open in, with the one that it does checked. It is disabled
// for a page that is on no site. Calls `on_pick` once the user picked another.
QMenu* create_site_container_menu(QWidget* parent, Function<URL::URL()> page_url, Function<void(Optional<u32>)> on_pick);

// Where the user makes, renames, recolours and removes containers, and sees which sites always open in each.
class ContainersDialog final : public QDialog {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit ContainersDialog(QWidget* parent);

    // Asks for a name and colour, starting from a container's own when one is given. Nothing if the user cancels.
    struct NameAndColor {
        QString name;
        QString color;
    };
    static Optional<NameAndColor> ask_for_name_and_color(QWidget* parent, QString const& title, Optional<NameAndColor> initial = {});

private:
    void reload();
    Optional<u32> selected_container_id() const;
    void update_buttons();

    void add_container();
    void edit_container();
    void remove_container();
    void reload_sites();
    void remove_site();

    QListWidget* m_list { nullptr };
    QPushButton* m_edit_button { nullptr };
    QPushButton* m_remove_button { nullptr };
    QListWidget* m_sites { nullptr };
    QPushButton* m_remove_site_button { nullptr };
};

}
