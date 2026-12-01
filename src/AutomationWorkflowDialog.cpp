#include "AutomationWorkflowDialog.h"
#include "AutomationSetupDialog.h"
#include "VariableManager.h"
#include <QJsonDocument>
#include <QUuid>
#include <QtWidgets>

using namespace Automation::Workflow;
struct AutomationWorkflowDialog::Impl
{
    AutomationWorkflowDialog* q;
    QString project, rootKey;
    OperationEditor editor;
    std::function<QJsonObject()> liveContext;
    Document current;
    Automation::Build built;
    QLineEdit* name;
    QCheckBox* dry;
    QSpinBox* limit;
    QComboBox* library;
    QJsonObject documents;
    QComboBox* roots;
    QLineEdit* workerName;
    QSpinBox* robot;
    QComboBox* stage;
    QTreeWidget* tree;
    QComboBox* palette;
    QListWidget* operations;
    QWidget* inspector;
    QFormLayout* form;
    QLabel* issues;
    QComboBox* programs;
    QPlainTextEdit* source;
    QPushButton* create;
    QTimer timer;
    bool applying = false;
    QMap<QString, StepSpec> registry;

    QPushButton* button(QLayout* layout, QString label, QString object, QString tip,
                        std::function<void()> action)
    {
        auto* b = new QPushButton(label);
        b->setObjectName(object);
        b->setToolTip(tip);
        layout->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, q, [action] { action(); });
        return b;
    }
    Impl(AutomationWorkflowDialog* owner, QString scope, OperationEditor factory)
        : q(owner), project(scope), editor(factory)
    {
        for (const auto& s : steps())
            registry[s.key] = s;
        q->setWindowTitle("Workflow Composer");
        q->setObjectName("workflowComposer");
        q->resize(1180, 780);
        q->setMinimumSize(960, 620);
        auto* layout = new QVBoxLayout(q);
        auto* toolbar = new QHBoxLayout;
        library = new QComboBox;
        library->setObjectName("workflowLibrary");
        library->setMinimumContentsLength(12);
        library->setMaximumWidth(200);
        library->setToolTip(
            "Saved workflows in this cell. Switching always enables Logic preview.");
        toolbar->addWidget(library);
        button(toolbar, "New", "workflowNew", "Save the current draft and start a new workflow.",
               [this]
               {
                   persist();
                   apply(blank());
               });
        name = new QLineEdit;
        name->setObjectName("workflowName");
        name->setPlaceholderText("Workflow name");
        toolbar->addWidget(name, 1);
        dry = new QCheckBox("Logic preview");
        dry->setObjectName("workflowDryRun");
        dry->setToolTip("Preview never sends motion, outputs, detector requests or resource locks. "
                        "Wait/detector outcomes are chosen in each step.");
        toolbar->addWidget(dry);
        limit = new QSpinBox;
        limit->setRange(1, 10000000);
        limit->setObjectName("workflowExecutionLimit");
        limit->setPrefix("Limit ");
        limit->setToolTip("Maximum executed workflow steps in one worker. Preview also caps loops "
                          "at 20 iterations.");
        toolbar->addWidget(limit);
        button(toolbar, "Open", "workflowOpen",
               "Import a workflow JSON. Imports always return to Logic preview.",
               [this]
               {
                   const auto path =
                       QFileDialog::getOpenFileName(q, "Open workflow", {}, "Workflow (*.json)");
                   if (path.isEmpty())
                       return;
                   Document d;
                   QString error;
                   if (load(path, &d, &error))
                   {
                       persist();
                       apply(d);
                       persist();
                   }
                   else
                       QMessageBox::warning(q, "Open workflow", error);
               });
        button(toolbar, "Save", "workflowSave",
               "Save the complete workflow and its calibrated operations.",
               [this]
               {
                   commit();
                   const auto path = QFileDialog::getSaveFileName(
                       q, "Save workflow", current.name + ".workflow.json", "Workflow (*.json)");
                   if (path.isEmpty())
                       return;
                   QString error;
                   if (!save(path, current, &error))
                       QMessageBox::warning(q, "Save workflow", error);
               });
        layout->addLayout(toolbar);
        auto* split = new QSplitter;
        layout->addWidget(split, 1);
        auto* libraryPanel = new QWidget;
        auto* ll = new QVBoxLayout(libraryPanel);
        ll->setContentsMargins(0, 0, 0, 0);
        roots = new QComboBox;
        roots->setObjectName("workflowRoot");
        roots->setToolTip("Workers become separate programs. Procedures are reused by Call steps.");
        ll->addWidget(roots);
        auto* rootActions = new QHBoxLayout;
        button(rootActions, "+ Worker", "workflowAddWorker",
               "Add a concurrent worker with its own robot.",
               [this]
               {
                   commit();
                   Worker w;
                   int n = 1;
                   QSet<QString> ids;
                   for (auto x : current.workers)
                       ids.insert(x.id);
                   while (ids.contains("worker" + QString::number(n)))
                       ++n;
                   w.id = "worker" + QString::number(n);
                   w.name = "Worker " + QString::number(n);
                   QSet<int> used;
                   for (auto x : current.workers)
                       used.insert(x.robot);
                   while (used.contains(w.robot))
                       ++w.robot;
                   current.workers.append(w);
                   reloadRoots("worker/" + w.id);
                   changed();
               });
        button(rootActions, "+ Procedure", "workflowAddProcedure",
               "Add a reusable sequence. Call graphs must not be recursive.",
               [this]
               {
                   commit();
                   int n = 1;
                   while (current.procedures.contains("procedure" + QString::number(n)))
                       ++n;
                   const auto key = "procedure" + QString::number(n);
                   current.procedures[key] = {};
                   reloadRoots("procedure/" + key);
                   changed();
               });
        ll->addLayout(rootActions);
        auto* wf = new QFormLayout;
        workerName = new QLineEdit;
        workerName->setObjectName("workflowWorkerName");
        robot = new QSpinBox;
        robot->setRange(-1, 999);
        robot->setSpecialValueText("Controller");
        robot->setObjectName("workflowWorkerRobot");
        robot->setToolTip("Controller (-1) runs logic, I/O and inspection without robot "
                          "operations. Robot workers own one physical robot each.");
        stage = new QComboBox;
        stage->setObjectName("workflowWorkerStage");
        for (const auto& value : QStringList{"Prepare", "Production", "Shutdown"})
            stage->addItem(value, value.toLower());
        stage->setToolTip("Prepare and Shutdown programs run alone; production workers may run "
                          "together on distinct robots.");
        wf->addRow("Name", workerName);
        wf->addRow("Robot", robot);
        wf->addRow("Stage", stage);
        ll->addLayout(wf);
        button(ll, "Remove", "workflowRemoveRoot",
               "Remove this sequence. Referencing Call steps remain visible as validation errors.",
               [this]
               {
                   commit();
                   const auto key = rootKey.section('/', 1);
                   if (rootKey.startsWith("worker/"))
                   {
                       for (int i = 0; i < current.workers.size(); ++i)
                           if (current.workers[i].id == key)
                           {
                               current.workers.removeAt(i);
                               break;
                           }
                   }
                   else
                       current.procedures.remove(key);
                   reloadRoots();
                   changed();
               });
        ll->addWidget(new QLabel("Operations"));
        operations = new QListWidget;
        operations->setObjectName("workflowOperations");
        ll->addWidget(operations, 1);
        auto* opActions = new QHBoxLayout;
        button(opActions, "+", "workflowAddOperation",
               "Configure a calibrated operation from any existing template.",
               [this] { editOperation({}); });
        button(opActions, "Edit", "workflowEditOperation",
               "Edit source, destination, tool and calibration for the selected operation.",
               [this]
               {
                   if (auto* item = operations->currentItem())
                       editOperation(item->data(Qt::UserRole).toString());
               });
        button(opActions, "−", "workflowRemoveOperation",
               "Remove this operation. Referencing steps must be changed before generation.",
               [this]
               {
                   if (auto* item = operations->currentItem())
                   {
                       current.operations.remove(item->data(Qt::UserRole).toString());
                       reloadOperations();
                       changed();
                   }
               });
        ll->addLayout(opActions);
        libraryPanel->setMinimumWidth(245);
        split->addWidget(libraryPanel);
        auto* flow = new QWidget;
        auto* fl = new QVBoxLayout(flow);
        fl->setContentsMargins(0, 0, 0, 0);
        auto* addRow = new QHBoxLayout;
        palette = new QComboBox;
        palette->setObjectName("workflowStepType");
        for (const auto& s : steps())
            palette->addItem(s.title, s.key);
        addRow->addWidget(palette, 1);
        button(addRow, "+", "workflowAddStep",
               "Add beside the selected step, or inside the selected branch.",
               [this] { addStep(); });
        fl->addLayout(addRow);
        tree = new QTreeWidget;
        tree->setObjectName("workflowSteps");
        tree->setHeaderLabels({"Step", "Value"});
        tree->setColumnWidth(0, 180);
        tree->setAlternatingRowColors(true);
        fl->addWidget(tree, 1);
        auto* order = new QHBoxLayout;
        button(order, "↑", "workflowMoveUp", "Move within the same branch.", [this] { move(-1); });
        button(order, "↓", "workflowMoveDown", "Move within the same branch.", [this] { move(1); });
        button(order, "Duplicate", "workflowDuplicate",
               "Duplicate the selected step and its children with new IDs.",
               [this]
               {
                   auto* item = tree->currentItem();
                   if (!item || isGroup(item))
                       return;
                   auto value = node(item);
                   reidentify(value);
                   insert(value, item->parent(), index(item) + 1);
                   changed();
               });
        button(order, "−", "workflowRemoveStep", "Remove the selected step and its children.",
               [this]
               {
                   auto* item = tree->currentItem();
                   if (item && !isGroup(item))
                   {
                       delete item;
                       changed();
                   }
               });
        fl->addLayout(order);
        split->addWidget(flow);
        auto* right = new QTabWidget;
        right->setObjectName("workflowDetails");
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        inspector = new QWidget;
        form = new QFormLayout(inspector);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        scroll->setWidget(inspector);
        right->addTab(scroll, "Step");
        auto* preview = new QWidget;
        auto* pl = new QVBoxLayout(preview);
        programs = new QComboBox;
        programs->setObjectName("workflowProgramPreview");
        pl->addWidget(programs);
        source = new QPlainTextEdit;
        source->setReadOnly(true);
        source->setLineWrapMode(QPlainTextEdit::NoWrap);
        source->setObjectName("workflowSourcePreview");
        pl->addWidget(source);
        right->addTab(preview, "G-Script");
        right->setMinimumWidth(300);
        split->addWidget(right);
        split->setSizes({260, 535, 355});
        issues = new QLabel;
        issues->setObjectName("workflowIssues");
        issues->setWordWrap(true);
        layout->addWidget(issues);
        auto* footer = new QHBoxLayout;
        button(footer, "Close", "workflowClose", "Keep this workflow draft in the cell.",
               [this] { q->reject(); });
        footer->addStretch();
        create =
            button(footer, "Create programs", "workflowCreatePrograms",
                   "Validate and save the workflow, then install its programs. Does not run them.",
                   [this]
                   {
                       rebuild();
                       if (!built.valid())
                           return;
                       persist();
                       QString error;
                       if (!VariableManager::instance().saveNow(&error))
                       {
                           QMessageBox::warning(q, "Save workflow", error);
                           return;
                       }
                       q->accept();
                   });
        layout->addLayout(footer);
        timer.setSingleShot(true);
        timer.setInterval(160);
        QObject::connect(&timer, &QTimer::timeout, q, [this] { rebuild(); });
        QObject::connect(library, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this](int)
                         {
                             if (applying)
                                 return;
                             const auto key = library->currentData().toString();
                             if (key == current.id)
                                 return;
                             Document doc;
                             QString error;
                             if (Document::fromJson(documents[key].toObject(), &doc, &error))
                             {
                                 persist();
                                 doc.dryRun = true;
                                 apply(doc);
                             }
                         });
        QObject::connect(name, &QLineEdit::textChanged, q, [this] { changed(); });
        QObject::connect(dry, &QCheckBox::toggled, q, [this] { changed(); });
        QObject::connect(limit, qOverload<int>(&QSpinBox::valueChanged), q, [this] { changed(); });
        QObject::connect(roots, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this](int)
                         {
                             if (!applying)
                             {
                                 commit();
                                 rootKey = roots->currentData().toString();
                                 loadTree();
                             }
                         });
        QObject::connect(workerName, &QLineEdit::textChanged, q,
                         [this]
                         {
                             if (rootKey.startsWith("worker/"))
                                 changed();
                         });
        QObject::connect(
            workerName, &QLineEdit::editingFinished, q,
            [this]
            {
                if (!rootKey.startsWith("procedure/"))
                    return;
                const auto old = rootKey.section('/', 1), key = workerName->text().trimmed();
                if (key == old)
                    return;
                if (!QRegularExpression("^[A-Za-z_][A-Za-z0-9_]{0,63}$").match(key).hasMatch() ||
                    current.procedures.contains(key))
                {
                    workerName->setText(old);
                    workerName->setToolTip("Use a unique identifier: letters, digits and "
                                           "underscore, starting with a letter.");
                    return;
                }
                for (const auto& w : current.workers)
                    if (w.id == key)
                    {
                        workerName->setText(old);
                        return;
                    }
                commit();
                current.procedures[key] = current.procedures.take(old);
                std::function<QJsonArray(QJsonArray)> rename = [&](QJsonArray list)
                {
                    QJsonArray result;
                    for (auto v : list)
                    {
                        auto s = v.toObject();
                        auto a = s["args"].toObject();
                        if (s["type"] == "call" && a["procedure"] == old)
                        {
                            a["procedure"] = key;
                            s["args"] = a;
                        }
                        for (auto branch : {"steps", "otherwise"})
                            if (s.contains(branch))
                                s[branch] = rename(s[branch].toArray());
                        result.append(s);
                    }
                    return result;
                };
                for (auto& w : current.workers)
                    w.steps = rename(w.steps);
                for (auto& p : current.procedures)
                    p = rename(p);
                reloadRoots("procedure/" + key);
                changed();
            });
        QObject::connect(robot, qOverload<int>(&QSpinBox::valueChanged), q, [this] { changed(); });
        QObject::connect(stage, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this] { changed(); });
        QObject::connect(tree, &QTreeWidget::currentItemChanged, q,
                         [this](QTreeWidgetItem*, QTreeWidgetItem*) { loadInspector(); });
        QObject::connect(programs, qOverload<int>(&QComboBox::currentIndexChanged), q,
                         [this](int i)
                         {
                             source->setPlainText(i >= 0 && i < built.programs.size()
                                                      ? built.programs[i].source
                                                      : QString());
                         });
        QObject::connect(q, &QDialog::finished, q, [this] { persist(); });
        documents = QJsonDocument::fromJson(VariableManager::instance()
                                                .getVarScoped(project, "Workflow.Documents")
                                                .toByteArray())
                        .object();
        Document draft;
        QString error;
        const auto bytes =
            VariableManager::instance().getVarScoped(project, "Workflow.Draft").toByteArray();
        if (!bytes.isEmpty() &&
            Document::fromJson(QJsonDocument::fromJson(bytes).object(), &draft, &error))
        {
            draft.dryRun = true;
            apply(draft);
        }
        else
            apply(blank());
    }
    bool isGroup(QTreeWidgetItem* item) const
    {
        return item->data(0, Qt::UserRole + 1).toBool();
    }
    int index(QTreeWidgetItem* item) const
    {
        return item->parent() ? item->parent()->indexOfChild(item)
                              : tree->indexOfTopLevelItem(item);
    }
    void reidentify(QJsonObject& s)
    {
        s["id"] = step(s["type"].toString())["id"];
        for (auto key : {"steps", "otherwise"})
            if (s.contains(key))
            {
                QJsonArray a;
                for (auto v : s[key].toArray())
                {
                    auto child = v.toObject();
                    reidentify(child);
                    a.append(child);
                }
                s[key] = a;
            }
    }
    QJsonObject node(QTreeWidgetItem* item) const
    {
        auto s = item->data(0, Qt::UserRole).toJsonObject();
        for (int i = 0; i < item->childCount(); ++i)
        {
            auto* group = item->child(i);
            s[group->data(0, Qt::UserRole + 2).toString()] = children(group);
        }
        return s;
    }
    QJsonArray children(QTreeWidgetItem* parent = nullptr) const
    {
        QJsonArray list;
        const int count = parent ? parent->childCount() : tree->topLevelItemCount();
        for (int i = 0; i < count; ++i)
            list.append(node(parent ? parent->child(i) : tree->topLevelItem(i)));
        return list;
    }
    void decorate(QTreeWidgetItem* item)
    {
        const auto s = item->data(0, Qt::UserRole).toJsonObject();
        const auto spec = registry[s["type"].toString()];
        item->setText(0,
                      spec.title.isEmpty() ? "Unsupported: " + s["type"].toString() : spec.title);
        item->setToolTip(0, spec.help);
        const auto args = s["args"].toObject();
        QStringList values;
        for (const auto& field : spec.fields)
            if (field.type != "boolean" && values.size() < 2)
                values << args[field.key].toVariant().toString();
        item->setText(1, values.join(" · "));
        item->setToolTip(1, values.join('\n'));
    }
    QTreeWidgetItem* insert(QJsonObject s, QTreeWidgetItem* parent = nullptr, int at = -1)
    {
        auto* item = new QTreeWidgetItem;
        item->setData(0, Qt::UserRole, s);
        if (parent)
            parent->insertChild(at < 0 ? parent->childCount() : at, item);
        else
            tree->insertTopLevelItem(at < 0 ? tree->topLevelItemCount() : at, item);
        decorate(item);
        const auto spec = registry[s["type"].toString()];
        for (int i = 0; i < spec.branches.size(); ++i)
        {
            auto* group = new QTreeWidgetItem(item);
            group->setText(0, spec.branches[i]);
            group->setData(0, Qt::UserRole + 1, true);
            group->setData(0, Qt::UserRole + 2, i == 0 ? "steps" : "otherwise");
            for (auto v : s[i == 0 ? "steps" : "otherwise"].toArray())
                insert(v.toObject(), group);
            group->setExpanded(true);
        }
        item->setExpanded(true);
        return item;
    }
    void commit()
    {
        if (applying)
            return;
        current.name = name->text();
        current.dryRun = dry->isChecked();
        current.executionLimit = limit->value();
        const auto key = rootKey.section('/', 1);
        if (rootKey.startsWith("worker/"))
            for (auto& w : current.workers)
                if (w.id == key)
                {
                    w.steps = children();
                    w.name = workerName->text();
                    w.robot = robot->value();
                    w.stage = stage->currentData().toString();
                    QSignalBlocker block(roots);
                    roots->setItemText(roots->findData(rootKey), w.name);
                }
        if (rootKey.startsWith("procedure/"))
            current.procedures[key] = children();
    }
    void changed()
    {
        if (!applying)
        {
            commit();
            persist();
            timer.start();
        }
    }
    void persist()
    {
        commit();
        documents[current.id] = current.toJson();
        VariableManager::instance().updateTypedVarScoped(
            project, "Workflow.Draft",
            QJsonDocument(current.toJson()).toJson(QJsonDocument::Compact));
        VariableManager::instance().updateTypedVarScoped(
            project, "Workflow.Documents", QJsonDocument(documents).toJson(QJsonDocument::Compact));
        VariableManager::instance().scheduleSave();
        reloadLibrary();
    }
    void reloadLibrary()
    {
        QSignalBlocker block(library);
        library->clear();
        for (auto it = documents.begin(); it != documents.end(); ++it)
            library->addItem(it.value().toObject()["name"].toString(), it.key());
        library->setCurrentIndex(library->findData(current.id));
    }
    void reloadRoots(QString selected = {})
    {
        applying = true;
        roots->clear();
        for (const auto& w : current.workers)
            roots->addItem(w.name, "worker/" + w.id);
        for (auto it = current.procedures.begin(); it != current.procedures.end(); ++it)
            roots->addItem("ƒ " + it.key(), "procedure/" + it.key());
        int i = roots->findData(selected.isEmpty() ? rootKey : selected);
        roots->setCurrentIndex(i < 0 ? 0 : i);
        rootKey = roots->currentData().toString();
        applying = false;
        loadTree();
    }
    void reloadOperations()
    {
        operations->clear();
        for (auto it = current.operations.begin(); it != current.operations.end(); ++it)
        {
            auto* item = new QListWidgetItem(it.value().name + " · " + it.key(), operations);
            item->setData(Qt::UserRole, it.key());
            item->setToolTip(it.key() + " · " + QString::number(int(it.value().kind)));
        }
    }
    void loadTree()
    {
        applying = true;
        tree->clear();
        QJsonArray list;
        const auto key = rootKey.section('/', 1);
        const bool worker = rootKey.startsWith("worker/");
        workerName->setEnabled(!rootKey.isEmpty());
        robot->setEnabled(worker);
        stage->setEnabled(worker);
        if (worker)
            for (const auto& w : current.workers)
                if (w.id == key)
                {
                    list = w.steps;
                    workerName->setText(w.name);
                    robot->setValue(w.robot);
                    stage->setCurrentIndex(stage->findData(w.stage));
                }
        if (!worker)
        {
            list = current.procedures.value(key);
            workerName->setText(key);
        }
        for (auto v : list)
            insert(v.toObject());
        applying = false;
        if (tree->topLevelItemCount())
            // Populate the inspector without preselecting virtual cells before the
            // native window exists (Qt Cocoa AX selected-children can cache them).
            tree->setCurrentItem(tree->topLevelItem(0), 0, QItemSelectionModel::NoUpdate);
        else
            loadInspector();
    }
    void apply(const Document& doc)
    {
        applying = true;
        current = doc;
        name->setText(current.name);
        dry->setChecked(current.dryRun);
        limit->setValue(current.executionLimit);
        applying = false;
        documents[current.id] = current.toJson();
        reloadLibrary();
        reloadOperations();
        reloadRoots();
        rebuild();
    }
    void addStep()
    {
        auto s = step(palette->currentData().toString());
        auto a = s["args"].toObject();
        if (s["type"] == "operation" && !current.operations.isEmpty())
        {
            const auto key = current.operations.firstKey();
            a["operation"] = key;
            const auto choices = roles(current.operations[key]);
            const auto preferred = "worker:" + QString::number(robot->value());
            a["role"] = choices.contains(preferred) ? preferred : choices.value(0);
        }
        if (s["type"] == "call" && !current.procedures.isEmpty())
            a["procedure"] = current.procedures.firstKey();
        s["args"] = a;
        auto* selected = tree->currentItem();
        auto* parent = selected && isGroup(selected) ? selected
                       : selected                    ? selected->parent()
                                                     : nullptr;
        auto* item = insert(s, parent, selected && !isGroup(selected) ? index(selected) + 1 : -1);
        tree->setCurrentItem(item);
        changed();
    }
    void move(int direction)
    {
        auto* item = tree->currentItem();
        if (!item || isGroup(item))
            return;
        auto* parent = item->parent();
        const int old = index(item), next = old + direction,
                  count = parent ? parent->childCount() : tree->topLevelItemCount();
        if (next < 0 || next >= count)
            return;
        if (parent)
        {
            parent->takeChild(old);
            parent->insertChild(next, item);
        }
        else
        {
            tree->takeTopLevelItem(old);
            tree->insertTopLevelItem(next, item);
        }
        tree->setCurrentItem(item);
        changed();
    }
    void loadInspector()
    {
        while (form->rowCount())
            form->removeRow(0);
        auto* item = tree->currentItem();
        if (!item || isGroup(item))
        {
            form->addRow(new QLabel("Select a step"));
            return;
        }
        const auto s = item->data(0, Qt::UserRole).toJsonObject();
        const auto spec = registry[s["type"].toString()];
        auto* title = new QLabel(spec.title);
        title->setToolTip(spec.help);
        form->addRow(title);
        const auto args = s["args"].toObject();
        auto update = [this, item](QString key, QJsonValue value)
        {
            auto s = item->data(0, Qt::UserRole).toJsonObject();
            auto a = s["args"].toObject();
            a[key] = value;
            s["args"] = a;
            item->setData(0, Qt::UserRole, s);
            decorate(item);
            changed();
        };
        for (const auto& field : spec.fields)
        {
            QWidget* widget = nullptr;
            const auto v = args[field.key];
            if (field.type == "boolean")
            {
                auto* box = new QCheckBox;
                box->setChecked(v.toBool());
                widget = box;
                QObject::connect(box, &QCheckBox::toggled, q,
                                 [update, key = field.key](bool b) { update(key, b); });
            }
            else if (field.type == "integer")
            {
                auto* spin = new QSpinBox;
                spin->setRange(field.minimum, field.maximum);
                spin->setValue(v.toInt());
                widget = spin;
                QObject::connect(spin, qOverload<int>(&QSpinBox::valueChanged), q,
                                 [update, key = field.key](int n) { update(key, n); });
            }
            else if (QStringList{"operation", "role", "procedure"}.contains(field.type))
            {
                auto* combo = new QComboBox;
                widget = combo;
                if (field.type == "operation")
                    for (auto it = current.operations.begin(); it != current.operations.end(); ++it)
                        combo->addItem(it.value().name, it.key());
                if (field.type == "procedure")
                    for (auto it = current.procedures.begin(); it != current.procedures.end(); ++it)
                        combo->addItem(it.key(), it.key());
                if (field.type == "role")
                    for (const auto& role :
                         roles(current.operations.value(args["operation"].toString())))
                        combo->addItem(role, role);
                int i = combo->findData(v.toString());
                if (i < 0)
                {
                    combo->addItem(v.toString() + " ?", v.toString());
                    i = combo->count() - 1;
                }
                combo->setCurrentIndex(i);
                QObject::connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), q,
                                 [this, combo, update, field](int)
                                 {
                                     update(field.key, combo->currentData().toString());
                                     if (field.type == "operation")
                                         QTimer::singleShot(0, q, [this] { loadInspector(); });
                                 });
            }
            else
            {
                auto* line = new QLineEdit(v.toString());
                widget = line;
                QObject::connect(line, &QLineEdit::textEdited, q,
                                 [update, key = field.key](const QString& value)
                                 { update(key, value); });
            }
            widget->setObjectName("workflowField_" + field.key);
            widget->setToolTip(field.help.isEmpty() ? spec.help : field.help);
            form->addRow(field.title, widget);
        }
    }
    void editOperation(QString key)
    {
        if (!editor)
            return;
        auto* dialog = editor(q);
        if (!dialog)
            return;
        if (auto* compose = dialog->findChild<QPushButton*>("automationCompose"))
            compose->hide();
        dialog->setWindowTitle("Operation Setup");
        if (auto* accept = dialog->findChild<QPushButton*>("automationCreatePrograms"))
        {
            accept->setText("Use operation");
            accept->setToolTip("Store this operation in the workflow library. No standalone "
                               "program is installed.");
        }
        if (key.isEmpty())
        {
            int n = 1;
            while (current.operations.contains("operation" + QString::number(n)))
                ++n;
            key = "operation" + QString::number(n);
            dialog->setRecipe(Automation::defaults(Automation::Kind::Fixed));
        }
        else
            dialog->setRecipe(current.operations[key]);
        QObject::connect(dialog, &QDialog::accepted, q,
                         [this, dialog, key]
                         {
                             current.operations[key] = dialog->recipe();
                             reloadOperations();
                             changed();
                             loadInspector();
                         });
        dialog->show();
    }
    void rebuild()
    {
        commit();
        if (liveContext)
        {
            const auto context = liveContext();
            for (auto& operation : current.operations)
                operation.calibrationContext = context;
        }
        built = compile(current);
        const auto chosen = programs->currentIndex();
        QSignalBlocker block(programs);
        programs->clear();
        for (const auto& p : built.programs)
            programs->addItem(p.name);
        programs->setCurrentIndex(qBound(0, chosen, programs->count() - 1));
        source->setPlainText(built.programs.isEmpty()
                                 ? QString()
                                 : built.programs[qMax(0, programs->currentIndex())].source);
        issues->setText(
            built.errors.isEmpty()
                ? QString("%1 · %2 program(s)")
                      .arg(current.dryRun ? "Preview" : "Ready")
                      .arg(built.programs.size())
                : QString("%1 issue(s) · %2").arg(built.errors.size()).arg(built.errors.first()));
        issues->setToolTip((built.errors + built.requirements).join('\n'));
        create->setEnabled(built.valid());
    }
};
AutomationWorkflowDialog::AutomationWorkflowDialog(const QString& p, OperationEditor editor,
                                                   QWidget* parent)
    : QDialog(parent), d(std::make_unique<Impl>(this, p, editor))
{
}
AutomationWorkflowDialog::~AutomationWorkflowDialog() = default;
Document AutomationWorkflowDialog::document() const
{
    d->commit();
    return d->current;
}
Automation::Build AutomationWorkflowDialog::result() const
{
    d->rebuild();
    return d->built;
}
void AutomationWorkflowDialog::setDocument(const Document& doc)
{
    d->apply(doc);
}
void AutomationWorkflowDialog::importRecipe(const Automation::Recipe& recipe)
{
    d->persist();
    d->apply(fromRecipe(recipe));
    d->persist();
}
void AutomationWorkflowDialog::persistDraft()
{
    d->persist();
}
void AutomationWorkflowDialog::setCalibrationContextProvider(std::function<QJsonObject()> provider)
{
    d->liveContext = std::move(provider);
    d->rebuild();
}
