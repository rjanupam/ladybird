/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/RefCounted.h>
#include <LibWebCommon/WebView/ContainerSites.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/Containers.h>
#include <UI/Qt/ContainersDialog.h>
#include <UI/Qt/StringUtils.h>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QVBoxLayout>

namespace Ladybird {

QIcon container_icon(StringView color_name)
{
    static constexpr int size = 16;
    QPixmap pixmap(size, size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Containers::color(color_name));
    painter.drawEllipse(QRectF(2, 2, size - 4, size - 4));
    return QIcon(pixmap);
}

// NB: Qt copies the slots it is given, which a Function can't be.
struct ContainerPickHandler : public RefCounted<ContainerPickHandler> {
    explicit ContainerPickHandler(Function<void(Optional<u32>)> function)
        : function(move(function))
    {
    }

    Function<void(Optional<u32>)> function;
};

QMenu* create_containers_menu(QString const& title, QWidget* parent, IncludeNoContainer include_no_container, Function<void(Optional<u32>)> on_pick)
{
    auto* menu = new QMenu(title, parent);
    auto shared_on_pick = make_ref_counted<ContainerPickHandler>(move(on_pick));
    QObject::connect(menu, &QMenu::aboutToShow, menu, [menu, include_no_container, shared_on_pick] {
        menu->clear();
        if (include_no_container == IncludeNoContainer::Yes) {
            auto* action = menu->addAction("No Container");
            QObject::connect(action, &QAction::triggered, menu, [shared_on_pick] { shared_on_pick->function({}); });
            menu->addSeparator();
        }
        for (auto const& container : Containers::the().all()) {
            auto* action = menu->addAction(container_icon(container.color), qstring_from_ak_string(container.name));
            QObject::connect(action, &QAction::triggered, menu, [shared_on_pick, id = container.id] { shared_on_pick->function(id); });
        }
        if (!Containers::the().all().is_empty())
            menu->addSeparator();
        auto* manage = menu->addAction("Manage Containers…");
        QObject::connect(manage, &QAction::triggered, menu, [menu] { Application::the().show_containers_dialog(menu->parentWidget()); });
    });
    return menu;
}

struct SiteContainerMenuHandlers : public RefCounted<SiteContainerMenuHandlers> {
    SiteContainerMenuHandlers(Function<URL::URL()> page_url, Function<void(Optional<u32>)> on_pick)
        : page_url(move(page_url))
        , on_pick(move(on_pick))
    {
    }

    Function<URL::URL()> page_url;
    Function<void(Optional<u32>)> on_pick;
};

QMenu* create_site_container_menu(QWidget* parent, Function<URL::URL()> page_url, Function<void(Optional<u32>)> on_pick)
{
    auto* menu = new QMenu("Al&ways Open This Site in", parent);
    auto handlers = make_ref_counted<SiteContainerMenuHandlers>(move(page_url), move(on_pick));
    QObject::connect(menu, &QMenu::aboutToShow, menu, [menu, handlers] {
        menu->clear();
        auto page_url = handlers->page_url();
        auto host = Containers::site_of(page_url);
        auto current = host.has_value() ? Containers::the().assignment_of_host(*host) : Optional<Containers::SiteAssignment> {};
        auto current_id = current.map([](auto const& assignment) { return assignment.container_id; });
        // NB: What is picked is for what the menu shows: the whole domain, if that is what has a container now.
        auto site = current.has_value() ? Optional<String> { current->site } : host;

        auto add_choice = [&](QAction* action, Optional<u32> id) {
            action->setEnabled(host.has_value());
            action->setCheckable(true);
            action->setChecked(host.has_value() && current_id == id);
            QObject::connect(action, &QAction::triggered, menu, [menu, handlers, site, current_id, id] {
                if (id == current_id)
                    return;
                if (Containers::the().assign_site(*site, id))
                    handlers->on_pick(id);
                else
                    QMessageBox::warning(menu->parentWidget(), "Containers", "The container of the site could not be changed.");
            });
        };
        add_choice(menu->addAction("Any Container"), {});
        menu->addSeparator();
        for (auto const& container : Containers::the().all())
            add_choice(menu->addAction(container_icon(container.color), qstring_from_ak_string(container.name)), container.id);
        if (auto whole_domain = Containers::site_with_subdomains_of(page_url); whole_domain.has_value()) {
            menu->addSeparator();
            auto domain = whole_domain->bytes_as_string_view().substring_view(WebView::container_site_wildcard.length());
            auto* action = menu->addAction(qformatted("Include All of {}", domain));
            action->setCheckable(true);
            action->setEnabled(current.has_value());
            action->setChecked(current.has_value() && current->includes_subdomains);
            QObject::connect(action, &QAction::triggered, menu, [menu, host, current, whole_domain] {
                // NB: The new site is there before the old one goes, so the page's host has its container throughout.
                auto const& new_site = current->includes_subdomains ? *host : *whole_domain;
                if (!Containers::the().assign_site(new_site, current->container_id) || !Containers::the().assign_site(current->site, {}))
                    QMessageBox::warning(menu->parentWidget(), "Containers", "The container of the site could not be changed.");
            });
        }
        if (!Containers::the().all().is_empty())
            menu->addSeparator();
        auto* manage = menu->addAction("Manage Containers…");
        QObject::connect(manage, &QAction::triggered, menu, [menu] { Application::the().show_containers_dialog(menu->parentWidget()); });
    });
    return menu;
}

static QString capitalized(StringView name)
{
    auto text = qstring_from_ak_string(name);
    if (!text.isEmpty())
        text[0] = text[0].toUpper();
    return text;
}

Optional<ContainersDialog::NameAndColor> ContainersDialog::ask_for_name_and_color(QWidget* parent, QString const& title, Optional<NameAndColor> initial)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);

    auto* name_edit = new QLineEdit(&dialog);
    name_edit->setPlaceholderText("Work, Shopping, Banking…");
    auto* color_picker = new QComboBox(&dialog);
    for (auto color_name : Containers::color_names())
        color_picker->addItem(container_icon(color_name), capitalized(color_name), qstring_from_ak_string(color_name));

    if (initial.has_value()) {
        name_edit->setText(initial->name);
        if (auto index = color_picker->findData(initial->color); index >= 0)
            color_picker->setCurrentIndex(index);
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    auto* ok_button = buttons->button(QDialogButtonBox::Ok);
    auto update_ok_button = [name_edit, ok_button] { ok_button->setEnabled(!name_edit->text().trimmed().isEmpty()); };
    update_ok_button();
    QObject::connect(name_edit, &QLineEdit::textChanged, &dialog, update_ok_button);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    auto* form = new QFormLayout;
    form->addRow("Name:", name_edit);
    form->addRow("Color:", color_picker);
    auto* layout = new QVBoxLayout(&dialog);
    layout->addLayout(form);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return {};
    return NameAndColor { .name = name_edit->text().trimmed(), .color = color_picker->currentData().toString() };
}

ContainersDialog::ContainersDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Containers");
    setMinimumWidth(360);

    auto* explanation = new QLabel("A tab in a container keeps its own cookies, site data, cache and permissions apart from tabs in "
                                   "other containers, so you can be signed in to a site as different people at once. History and "
                                   "bookmarks are shared.",
        this);
    explanation->setWordWrap(true);

    m_list = new QListWidget(this);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this] {
        update_buttons();
        reload_sites();
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this] { edit_container(); });

    auto* add_button = new QPushButton("Add…", this);
    m_edit_button = new QPushButton("Edit…", this);
    m_remove_button = new QPushButton("Remove", this);
    connect(add_button, &QPushButton::clicked, this, [this] { add_container(); });
    connect(m_edit_button, &QPushButton::clicked, this, [this] { edit_container(); });
    connect(m_remove_button, &QPushButton::clicked, this, [this] { remove_container(); });

    auto* side_buttons = new QVBoxLayout;
    side_buttons->addWidget(add_button);
    side_buttons->addWidget(m_edit_button);
    side_buttons->addWidget(m_remove_button);
    side_buttons->addStretch();

    auto* list_row = new QHBoxLayout;
    list_row->addWidget(m_list, 1);
    list_row->addLayout(side_buttons);

    m_sites = new QListWidget(this);
    m_sites->setSelectionMode(QAbstractItemView::SingleSelection);
    m_remove_site_button = new QPushButton("Remove Site", this);
    connect(m_sites, &QListWidget::itemSelectionChanged, this, [this] { m_remove_site_button->setEnabled(!m_sites->selectedItems().isEmpty()); });
    connect(m_remove_site_button, &QPushButton::clicked, this, [this] { remove_site(); });

    auto* sites_row = new QHBoxLayout;
    sites_row->addWidget(m_sites, 1);
    sites_row->addWidget(m_remove_site_button, 0, Qt::AlignTop);

    auto* close_buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(close_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* layout = new QVBoxLayout(this);
    layout->addWidget(explanation);
    layout->addLayout(list_row);
    layout->addWidget(new QLabel("Sites that always open in the selected container:", this));
    layout->addLayout(sites_row);
    layout->addWidget(close_buttons);

    connect(&Containers::the(), &Containers::changed, this, [this] { reload(); });
    reload();
}

void ContainersDialog::reload()
{
    auto selected = selected_container_id();
    m_list->clear();
    for (auto const& container : Containers::the().all()) {
        auto* item = new QListWidgetItem(container_icon(container.color), qstring_from_ak_string(container.name), m_list);
        item->setData(Qt::UserRole, container.id);
        if (selected == container.id)
            item->setSelected(true);
    }
    update_buttons();
    reload_sites();
}

void ContainersDialog::reload_sites()
{
    m_sites->clear();
    auto id = selected_container_id();
    if (auto const* container = id.has_value() ? Containers::the().find(*id) : nullptr) {
        for (auto const& site : container->sites) {
            auto text = site.bytes_as_string_view();
            auto* item = new QListWidgetItem(m_sites);
            item->setData(Qt::UserRole, qstring_from_ak_string(site));
            if (text.starts_with(WebView::container_site_wildcard))
                item->setText(qformatted("{} and its subdomains", text.substring_view(WebView::container_site_wildcard.length())));
            else
                item->setText(qstring_from_ak_string(site));
        }
    }
    m_remove_site_button->setEnabled(false);
}

void ContainersDialog::remove_site()
{
    auto items = m_sites->selectedItems();
    if (items.isEmpty())
        return;
    if (!Containers::the().assign_site(ak_string_from_qstring(items.first()->data(Qt::UserRole).toString()), {}))
        QMessageBox::warning(this, "Containers", "The site could not be removed.");
}

Optional<u32> ContainersDialog::selected_container_id() const
{
    auto items = m_list->selectedItems();
    if (items.isEmpty())
        return {};
    return items.first()->data(Qt::UserRole).toUInt();
}

void ContainersDialog::update_buttons()
{
    auto has_selection = selected_container_id().has_value();
    m_edit_button->setEnabled(has_selection);
    m_remove_button->setEnabled(has_selection);
}

void ContainersDialog::add_container()
{
    auto answer = ask_for_name_and_color(this, "New Container");
    if (!answer.has_value())
        return;
    if (!Containers::the().create(answer->name, ak_byte_string_from_qstring(answer->color)).has_value())
        QMessageBox::warning(this, "Containers", "The container could not be created.");
}

void ContainersDialog::edit_container()
{
    auto id = selected_container_id();
    if (!id.has_value())
        return;
    auto const* container = Containers::the().find(*id);
    if (!container)
        return;

    auto answer = ask_for_name_and_color(this, "Edit Container", NameAndColor { .name = qstring_from_ak_string(container->name), .color = qstring_from_ak_string(container->color) });
    if (!answer.has_value())
        return;
    if (!Containers::the().update(*id, answer->name, ak_byte_string_from_qstring(answer->color)))
        QMessageBox::warning(this, "Containers", "The container could not be changed.");
}

void ContainersDialog::remove_container()
{
    auto id = selected_container_id();
    if (!id.has_value())
        return;
    auto const* container = Containers::the().find(*id);
    if (!container)
        return;

    auto name = qstring_from_ak_string(container->name);
    auto answer = QMessageBox::question(this, "Remove Container",
        qformatted("Remove “{}”? Its cookies, site data, cache and permissions are deleted for good.", container->name));
    if (answer != QMessageBox::Yes)
        return;
    if (!Containers::the().remove(*id))
        QMessageBox::warning(this, "Containers", QString("“%1” could not be removed. Close its tabs first.").arg(name));
}

}
