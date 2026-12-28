/*
 * TreeView.
 *
 * Built on GTK4's list machinery (GtkListView + GtkTreeListModel), not on
 * GtkTreeView, which has been deprecated since 4.10 -- a new toolkit should
 * not be founded on something already on its way out.
 *
 * The API is Gambas-shaped: nodes are addressed by string key, and a child is
 * placed by naming its parent's key.
 *
 *   this.Tree1.Add("forms", "Forms");
 *   this.Tree1.Add("Form1.form", "Form1", "forms", "text-x-generic");
 *
 * The fourth argument is an icon name from the desktop's theme (or the
 * project's own icons/), like Button.Icon.
 */
#include "bta.h"

#include <string.h>

/* ------------------------------------------------------------------ node */

#define BTA_TYPE_TREE_NODE (bta_tree_node_get_type())
G_DECLARE_FINAL_TYPE(BtaTreeNode, bta_tree_node, BTA, TREE_NODE, GObject)

struct _BtaTreeNode {
    GObject     parent_instance;
    char       *key;
    char       *text;
    char       *icon;          /* icon name, or NULL for a node with none */
    char       *tooltip;       /* what the pointer resting on the row says, or NULL */
    GListStore *children;      /* of BtaTreeNode, created lazily */
    /* Borrowed: the parent's store holds this node, so the parent outlives it.
     * Expanding needs it, because a row only exists once its ancestors are
     * open -- the chain has to be walked from the root, not from the node. */
    BtaTreeNode *parent;
    bool         waiting;      /* a root still to land: see `tree_land` */
};

G_DEFINE_FINAL_TYPE(BtaTreeNode, bta_tree_node, G_TYPE_OBJECT)

static void bta_tree_node_finalize(GObject *object)
{
    BtaTreeNode *self = BTA_TREE_NODE(object);

    g_free(self->key);
    g_free(self->text);
    g_free(self->icon);
    g_free(self->tooltip);
    g_clear_object(&self->children);

    G_OBJECT_CLASS(bta_tree_node_parent_class)->finalize(object);
}

/* Emitted on a node whose text, icon or tooltip changed; the row drawn for it
 * listens while it is bound. See `tree_set_one`. */
static guint node_changed_signal;

static void bta_tree_node_class_init(BtaTreeNodeClass *klass)
{
    node_changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(klass),
                                       G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 0);
    G_OBJECT_CLASS(klass)->finalize = bta_tree_node_finalize;
}

static void bta_tree_node_init(BtaTreeNode *self) { }

static BtaTreeNode *tree_node_new(const char *key, const char *text,
                                  const char *icon)
{
    BtaTreeNode *node = g_object_new(BTA_TYPE_TREE_NODE, NULL);
    node->key      = g_strdup(key);
    node->text     = g_strdup(text);
    node->icon     = icon && *icon ? g_strdup(icon) : NULL;
    node->children = g_list_store_new(BTA_TYPE_TREE_NODE);
    return node;
}

/* ------------------------------------------------------------- the widget */

/* Kept on the list view: the roots, and a key -> node index so Add() and the
 * Key property do not have to walk the tree. */
#define ROOT_KEY  "bta-tree-root"
#define INDEX_KEY "bta-tree-index"
/* Whether a node added now comes open. On by default: a project tree wants to
 * be readable at a glance, and that is what this widget always did. */
#define AUTOEXPAND_KEY "bta-tree-autoexpand"

static GListStore *tree_roots(BtaWidget *w)
{
    return g_object_get_data(G_OBJECT(w->inner), ROOT_KEY);
}

static GHashTable *tree_index(BtaWidget *w)
{
    return g_object_get_data(G_OBJECT(w->inner), INDEX_KEY);
}

/*
 * **The roots added in one go reach the view in one change.** GTK answers every
 * change to a list by walking all of it, so a tree filled with `Add` in a loop
 * -- the only way there is to fill one -- took 3.3 s for 8000 nodes. A root
 * waits here instead, and what is hung from it goes into a store nothing is
 * looking at yet, which costs nothing.
 *
 * **Nobody can tell**: whatever asks about rows goes through `tree_selection`,
 * which lands them first, and an idle ahead of the next frame lands them for a
 * program that asks nothing. What `Count`, `Exists` and `SetText` answer is in
 * the index, which has a node from the moment it is added.
 */
#define WAITING_KEY "bta-tree-waiting"

typedef struct {
    GPtrArray *nodes;          /* of BtaTreeNode, owned, in the order added */
    guint      source;
} TreeWaiting;

static void tree_waiting_free(gpointer p)
{
    TreeWaiting *q = p;

    g_clear_handle_id(&q->source, g_source_remove);
    g_ptr_array_unref(q->nodes);
    g_free(q);
}

static void tree_land_in(GtkWidget *view)
{
    TreeWaiting *q = g_object_get_data(G_OBJECT(view), WAITING_KEY);

    if (!q || !q->nodes->len)
        return;

    /* Taken out before the store is told, which may come back here. */
    GPtrArray *nodes = q->nodes;

    q->nodes = g_ptr_array_new_with_free_func(g_object_unref);
    g_clear_handle_id(&q->source, g_source_remove);
    for (guint i = 0; i < nodes->len; i++)
        BTA_TREE_NODE(nodes->pdata[i])->waiting = false;

    GListStore *roots = g_object_get_data(G_OBJECT(view), ROOT_KEY);

    g_list_store_splice(roots, g_list_model_get_n_items(G_LIST_MODEL(roots)), 0,
                        nodes->pdata, nodes->len);
    g_ptr_array_unref(nodes);
}

static void tree_land(BtaWidget *w)
{
    tree_land_in(w->inner);
}

/* Given the view and not the control: the source goes with the queue, which is
 * the view's own. */
static gboolean tree_land_cb(gpointer data)
{
    TreeWaiting *q = g_object_get_data(G_OBJECT(data), WAITING_KEY);

    q->source = 0;
    tree_land_in(data);
    return G_SOURCE_REMOVE;
}

static void tree_wait(BtaWidget *w, BtaTreeNode *node)
{
    TreeWaiting *q = g_object_get_data(G_OBJECT(w->inner), WAITING_KEY);

    if (!q) {
        q = g_new0(TreeWaiting, 1);
        q->nodes = g_ptr_array_new_with_free_func(g_object_unref);
        g_object_set_data_full(G_OBJECT(w->inner), WAITING_KEY, q, tree_waiting_free);
    }
    node->waiting = true;
    g_ptr_array_add(q->nodes, g_object_ref(node));
    if (!q->source)
        q->source = g_idle_add_full(G_PRIORITY_DEFAULT, tree_land_cb, w->inner, NULL);
}

/* Whether the branch this node is in has not reached the view. */
static bool tree_waits(BtaTreeNode *node)
{
    while (node->parent)
        node = node->parent;
    return node->waiting;
}

static GtkSingleSelection *tree_selection(BtaWidget *w)
{
    tree_land(w);
    return GTK_SINGLE_SELECTION(
        gtk_list_view_get_model(GTK_LIST_VIEW(w->inner)));
}

static GtkTreeListModel *tree_model(BtaWidget *w)
{
    return GTK_TREE_LIST_MODEL(
        gtk_single_selection_get_model(tree_selection(w)));
}

static bool tree_autoexpands(BtaWidget *w)
{
    return g_object_get_data(G_OBJECT(w->inner), AUTOEXPAND_KEY) != NULL;
}

/*
 * What this widget's nodes are, for the walk that reaches their rows.
 *
 * The walk itself is `bta_treerows.c`, shared with `TableView` -- the two had a
 * copy each of the same scan, down to the comment, and the scan is what made
 * filling a tree quadratic. All that differs between them is the node type, so
 * all that is declared here is the node type.
 */
static gpointer tree_shape_parent(gpointer node)
{
    return BTA_TREE_NODE(node)->parent;
}

static GListModel *tree_shape_children(gpointer node)
{
    return G_LIST_MODEL(BTA_TREE_NODE(node)->children);
}

static GListModel *tree_shape_roots(BtaWidget *w)
{
    return G_LIST_MODEL(tree_roots(w));
}

static const BtaTreeShape tree_shape = {
    tree_shape_parent, tree_shape_children, tree_shape_roots,
};

static GtkTreeListRow *tree_row_of(BtaWidget *w, BtaTreeNode *node)
{
    return bta_tree_row_of(w, tree_model(w), node, &tree_shape);
}

static void tree_set_expanded(BtaWidget *w, BtaTreeNode *node, bool open)
{
    bta_tree_set_expanded(w, tree_model(w), node, open, &tree_shape);
}

static void tree_reveal(BtaWidget *w, BtaTreeNode *node, bool with_node)
{
    bta_tree_reveal(w, tree_model(w), node, with_node, &tree_shape);
}

/*
 * Always hand back the store, even when empty.  Returning NULL for a childless
 * node marks it a leaf permanently: GtkTreeListModel asks once, and a child
 * added afterwards would never appear.  Since Add() takes a parent by key, a
 * parent is routinely inserted before its children.
 *
 * The cost is that GTK would draw a disclosure arrow on every node, which
 * on_bind_row hides for the ones that have nothing under them.
 */
static GListModel *tree_child_model(gpointer item, gpointer user_data)
{
    BtaTreeNode *node = item;
    return G_LIST_MODEL(g_object_ref(node->children));
}

/*
 * A row is an icon and a label in a box, even for the nodes that have no icon:
 * rows are recycled, so building one shape and hiding what a given node does
 * not use costs nothing and keeps the labels of a tree lined up with each
 * other whether or not its nodes all carry one.
 */
#define ROW_ICON_KEY "bta-row-icon"

static void on_setup_row(GtkSignalListItemFactory *f, GtkListItem *item, gpointer u)
{
    GtkWidget *box      = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *icon     = gtk_image_new();
    GtkWidget *label    = gtk_label_new("");
    GtkWidget *expander = gtk_tree_expander_new();

    gtk_label_set_xalign(GTK_LABEL(label), 0.0f);
    gtk_box_append(GTK_BOX(box), icon);
    gtk_box_append(GTK_BOX(box), label);

    /* The label is what on_bind_row wants most, so it stays reachable as the
     * box's last child; the image is tagged rather than found by position. */
    g_object_set_data(G_OBJECT(box), ROW_ICON_KEY, icon);

    gtk_tree_expander_set_child(GTK_TREE_EXPANDER(expander), box);
    gtk_list_item_set_child(item, expander);
}

/* Watched per bound row: a parent is normally added before its children, so
 * whether it has anything to disclose is only known later. */
#define WATCH_MODEL_KEY   "bta-watched-children"
#define WATCH_HANDLER_KEY "bta-watch-handler"

static void update_expander(GListModel *children, guint pos, guint removed,
                            guint added, gpointer expander)
{
    gtk_tree_expander_set_hide_expander(GTK_TREE_EXPANDER(expander),
                                        g_list_model_get_n_items(children) == 0);
}

#define WATCH_NODE_KEY    "bta-watched-node"
#define WATCH_CHANGED_KEY "bta-watch-changed"

/* What a row shows of its node: when it is bound, and again when the node says
 * it changed. */
static void tree_row_fill(BtaTreeNode *node, gpointer expander)
{
    GtkWidget *box   = gtk_tree_expander_get_child(GTK_TREE_EXPANDER(expander));
    GtkWidget *icon  = g_object_get_data(G_OBJECT(box), ROW_ICON_KEY);
    GtkWidget *label = gtk_widget_get_last_child(box);

    gtk_label_set_text(GTK_LABEL(label), node ? node->text : "");
    /* Rows are recycled, so a row with no tooltip must say so rather than keep
     * the one the node before it left. */
    gtk_widget_set_tooltip_text(GTK_WIDGET(expander),
                                node && node->tooltip ? node->tooltip : NULL);

    /* An icon the theme does not really have is dropped rather than shown as
     * the broken-image glyph -- the same bargain Button.Icon makes, and for the
     * same reason: a name that resolves to nothing is worse than no name. */
    bool has_icon = node && node->icon && bta_icon_available(box, node->icon);
    if (has_icon)
        bta_image_set_icon(icon, node->icon);
    gtk_widget_set_visible(icon, has_icon);
}

static void on_bind_row(GtkSignalListItemFactory *f, GtkListItem *item, gpointer u)
{
    GtkTreeExpander *expander = GTK_TREE_EXPANDER(gtk_list_item_get_child(item));
    GtkTreeListRow  *row      = gtk_list_item_get_item(item);

    gtk_tree_expander_set_list_row(expander, row);

    BtaTreeNode *node = gtk_tree_list_row_get_item(row);

    tree_row_fill(node, expander);

    if (node) {
        gulong changed = g_signal_connect(node, "changed",
                                          G_CALLBACK(tree_row_fill), expander);
        g_object_set_data(G_OBJECT(item), WATCH_CHANGED_KEY,
                          GSIZE_TO_POINTER(changed));
        g_object_set_data_full(G_OBJECT(item), WATCH_NODE_KEY,
                               g_object_ref(node), g_object_unref);

        GListModel *children = G_LIST_MODEL(node->children);
        update_expander(children, 0, 0, 0, expander);

        gulong id = g_signal_connect(children, "items-changed",
                                     G_CALLBACK(update_expander), expander);
        g_object_set_data(G_OBJECT(item), WATCH_HANDLER_KEY, GSIZE_TO_POINTER(id));
        g_object_set_data_full(G_OBJECT(item), WATCH_MODEL_KEY,
                               g_object_ref(children), g_object_unref);
    }
    g_clear_object(&node);
}

/* Rows are recycled, so the watch has to come off with the row. */
static void on_unbind_row(GtkSignalListItemFactory *f, GtkListItem *item, gpointer u)
{
    GObject *model = g_object_get_data(G_OBJECT(item), WATCH_MODEL_KEY);
    gulong   id    = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(item),
                                                        WATCH_HANDLER_KEY));
    if (model && id)
        g_signal_handler_disconnect(model, id);

    GObject *node    = g_object_get_data(G_OBJECT(item), WATCH_NODE_KEY);
    gulong   changed = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(item),
                                                          WATCH_CHANGED_KEY));
    if (node && changed)
        g_signal_handler_disconnect(node, changed);

    g_object_set_data(G_OBJECT(item), WATCH_CHANGED_KEY, NULL);
    g_object_set_data(G_OBJECT(item), WATCH_NODE_KEY, NULL);
    g_object_set_data(G_OBJECT(item), WATCH_HANDLER_KEY, NULL);
    g_object_set_data(G_OBJECT(item), WATCH_MODEL_KEY, NULL);
}

static guint tree_selected_count(BtaWidget *w)
{
    return gtk_single_selection_get_selected(tree_selection(w)) != GTK_INVALID_LIST_POSITION;
}

static void on_tree_selection(GtkSelectionModel *model, guint pos, guint n,
                              gpointer user_data)
{
    bta_select_signal(user_data, tree_selected_count);
}

static void on_tree_items(GListModel *model, guint pos, guint removed,
                          guint added, gpointer user_data)
{
    if (removed)
        bta_select_left(user_data, tree_selected_count);
}

static void on_tree_activate(GtkListView *view, guint position, gpointer user_data)
{
    bta_emit((BtaWidget *)user_data, "Activate", 0, NULL);
}

static void build_tree(BtaWidget *w)
{
    GListStore *roots = g_list_store_new(BTA_TYPE_TREE_NODE);

    GtkTreeListModel *tree = gtk_tree_list_model_new(
        G_LIST_MODEL(roots),          /* takes ownership */
        FALSE,                        /* rows are GtkTreeListRow, not passthrough */
        TRUE,                         /* autoexpand: the model's, as TableView's
                                       * has always been -- see below */
        tree_child_model, NULL, NULL);

    GtkSingleSelection *selection =
        gtk_single_selection_new(G_LIST_MODEL(tree));
    gtk_single_selection_set_autoselect(selection, FALSE);
    gtk_single_selection_set_can_unselect(selection, TRUE);

    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup",  G_CALLBACK(on_setup_row),  NULL);
    g_signal_connect(factory, "bind",   G_CALLBACK(on_bind_row),   NULL);
    g_signal_connect(factory, "unbind", G_CALLBACK(on_unbind_row), NULL);

    w->inner = gtk_list_view_new(GTK_SELECTION_MODEL(selection), factory);
    bta_list_view_focus_init(w->inner);
#if GTK_CHECK_VERSION(4, 12, 0)
    /* Tab leaves the tree, as it does every other list, and comes back to the row
     * it left: GTK's default walks each row, and backwards starts at the last. */
    gtk_list_view_set_tab_behavior(GTK_LIST_VIEW(w->inner), GTK_LIST_TAB_ITEM);
#endif

    /* The roots outlive the tree model only through this reference. */
    g_object_set_data_full(G_OBJECT(w->inner), ROOT_KEY, g_object_ref(roots),
                           g_object_unref);
    g_object_set_data_full(G_OBJECT(w->inner), INDEX_KEY,
                           g_hash_table_new(g_str_hash, g_str_equal),
                           (GDestroyNotify)g_hash_table_destroy);
    /* On unless turned off, which is what this widget always did. */
    g_object_set_data(G_OBJECT(w->inner), AUTOEXPAND_KEY, GINT_TO_POINTER(1));

    w->gtk = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(w->gtk),
                                   GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(w->gtk), w->inner);

    /* The selection model is not the widget: the finaliser has to be told, or
     * this handler outlives us and fires into freed memory. */
    g_signal_connect(selection, "items-changed", G_CALLBACK(on_tree_items), w);
    g_signal_connect(selection, "selection-changed",
                     G_CALLBACK(on_tree_selection), w);
    bta_widget_watch(w, selection);
    g_signal_connect(w->inner, "activate", G_CALLBACK(on_tree_activate), w);
}

/* ------------------------------------------------------------------- API */

static BtaTreeNode *selected_node(BtaWidget *w)
{
    GtkSingleSelection *sel  = tree_selection(w);
    gpointer            item = gtk_single_selection_get_selected_item(sel);

    if (!item)
        return NULL;
    /* Borrowed: the row owns its item, and the model owns the row. */
    BtaTreeNode *node = gtk_tree_list_row_get_item(GTK_TREE_LIST_ROW(item));
    if (node)
        g_object_unref(node);
    return node;
}

/* An argument as text, or NULL for one that is not there. A number is as good as
 * its digits: a key out of a database is one. False when the conversion threw. */
static bool tree_text(JSContext *ctx, int argc, JSValueConst *argv, int i,
                      const char **out)
{
    *out = NULL;
    if (i >= argc || JS_IsUndefined(argv[i]) || JS_IsNull(argv[i]))
        return true;
    *out = bta_to_text(ctx, argv[i], "Add");
    return *out != NULL;
}

static JSValue tree_add(JSContext *ctx, JSValueConst this_val,
                        int argc, JSValueConst *argv)
{
    /* All of it before the tree is looked at: reading one may run the program. */
    const char *key = NULL, *text = NULL, *parent = NULL;

    if (!tree_text(ctx, argc, argv, 0, &key) ||
        !tree_text(ctx, argc, argv, 1, &text) ||
        !tree_text(ctx, argc, argv, 2, &parent)) {
        JS_FreeCString(ctx, key);
        JS_FreeCString(ctx, text);
        JS_FreeCString(ctx, parent);
        return JS_EXCEPTION;
    }

    BtaWidget *w = bta_this(ctx, this_val);

    if (!w || !key || !*key) {
        JS_FreeCString(ctx, key);
        JS_FreeCString(ctx, text);
        JS_FreeCString(ctx, parent);
        return !w ? JS_EXCEPTION
                  : JS_ThrowTypeError(ctx, "Add(key, text, [parentKey], [icon]) needs a key");
    }

    GHashTable *index = tree_index(w);
    if (g_hash_table_contains(index, key)) {
        JSValue e = JS_ThrowRangeError(ctx, "the tree already has a '%s'", key);
        JS_FreeCString(ctx, key);
        JS_FreeCString(ctx, text);
        JS_FreeCString(ctx, parent);
        return e;
    }

    const char *icon = NULL;
    if (!tree_text(ctx, argc, argv, 3, &icon)) {
        JS_FreeCString(ctx, key);
        JS_FreeCString(ctx, text);
        JS_FreeCString(ctx, parent);
        return JS_EXCEPTION;
    }

    GListStore *into = tree_roots(w);
    if (parent && *parent) {
        BtaTreeNode *pnode = g_hash_table_lookup(index, parent);
        if (!pnode) {
            JSValue e = JS_ThrowRangeError(ctx, "no node '%s' to hang '%s' from",
                                           parent, key);
            JS_FreeCString(ctx, key);
            JS_FreeCString(ctx, text);
            JS_FreeCString(ctx, parent);
            JS_FreeCString(ctx, icon);
            return e;
        }
        into = pnode->children;
    }

    BtaTreeNode *node = tree_node_new(key, text ? text : key, icon);
    node->parent = (into == tree_roots(w)) ? NULL
                                           : g_hash_table_lookup(index, parent);
    if (node->parent)
        g_list_store_append(into, node);      /* the store takes its own ref */
    else
        tree_wait(w, node);

    /* The index borrows; the key string belongs to the node. */
    g_hash_table_insert(index, node->key, node);

    /*
     * **Opening is the model's job, which is what `TableView` always did.**
     *
     * This used to open the node by hand on every `Add`, under a comment saying
     * the model's own autoexpand *"would undo every Collapse"*. `TableView` has
     * passed `autoexpand` to `gtk_tree_list_model_new` since it grew a tree, and
     * measured side by side the two answer the same on all three questions a
     * mechanism can differ on: a childless node reads open, an explicit
     * `CollapseNode` survives until the node gains another child, and with
     * `AutoExpand` off nothing opens itself. `tests/widgets` pins all three
     * against both controls.
     *
     * So the fear was of something neither does, and the hand-rolled version
     * cost a reveal per node -- which, before the descent in `bta_treerows.c`,
     * was a scan of everything on screen per node. Filling 1600 flat nodes was
     * 328 ms and is 53; the table is in `docs/widgets.md`.
     *
     * **Both halves, because each answers a different one of the three.** The
     * model's autoexpand opens a row as it arrives, which is what makes a
     * childless node read open; it does *not* reopen a row that was collapsed
     * by hand and then gained a child -- measured -- and this line is what
     * does, exactly as `table_add_node` does it. One without the other is a
     * behaviour change, which is how this was found.
     */
    if (node->parent && tree_autoexpands(w) && !tree_waits(node))
        tree_reveal(w, node->parent, true);

    g_object_unref(node);

    JS_FreeCString(ctx, key);
    JS_FreeCString(ctx, text);
    JS_FreeCString(ctx, parent);
    JS_FreeCString(ctx, icon);
    return JS_UNDEFINED;
}

/*
 * `RemoveNode(key)` -- the node and everything under it. It is not `Remove`,
 * which is every control's own detach: a subclass member that shadowed the base
 * one meant a `TreeView` could not be taken out of its container by the
 * documented verb, and `Remove(key)` and `Remove()` read as one thing.
 *
 * A tree that could only be emptied whole was the one gap the four list controls
 * did not share: `ListBox` and `TableView` both take a row out, and this had to
 * be rebuilt from nothing to lose one branch. Removing the subtree with it is
 * not a convenience either -- a node whose parent is gone is not something this
 * control can show, so the alternative would be orphans nothing draws.
 */
static void tree_forget(BtaWidget *w, BtaTreeNode *node)
{
    GListModel *kids = G_LIST_MODEL(node->children);

    for (guint i = g_list_model_get_n_items(kids); i > 0; i--) {
        BtaTreeNode *child = g_list_model_get_item(kids, i - 1);
        tree_forget(w, child);
        g_object_unref(child);
    }
    if (node->key)
        g_hash_table_remove(tree_index(w), node->key);
}

static JSValue tree_remove(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    if (argc < 1)
        return JS_ThrowTypeError(ctx, "RemoveNode(key) expects a node's key");

    const char *key = JS_ToCString(ctx, argv[0]);
    if (!key)
        return JS_EXCEPTION;

    tree_land(w);
    BtaTreeNode *node = g_hash_table_lookup(tree_index(w), key);
    if (!node) {
        JSValue e = JS_ThrowRangeError(ctx, "RemoveNode: there is no node '%s'", key);
        JS_FreeCString(ctx, key);
        return e;
    }
    JS_FreeCString(ctx, key);

    /* Held across the removal: the store's is the only reference, and dropping
     * it first would finalise the node while its own subtree is being walked. */
    g_object_ref(node);

    bta_select_hold(w, tree_selected_count);
    GListStore *store = node->parent ? node->parent->children : tree_roots(w);
    guint       at    = 0;
    GtkWidget  *focus = bta_list_view_focus_lend(w->inner);

    tree_forget(w, node);
    if (g_list_store_find(store, node, &at))
        g_list_store_remove(store, at);
    bta_list_view_focus_back(w->inner, focus);
    g_object_unref(node);
    bta_select_settle(w, tree_selected_count);
    return JS_UNDEFINED;
}

/*
 * `SetText(key, text)` and `SetIcon(key, name)` -- a node after it was added.
 *
 * **A node used to be write-once.** Its text and its icon were arguments to
 * `Add` and there was no way to change either: renaming a file in a project tree
 * meant rebuilding the branch, and marking one as modified could not be done at
 * all. `TableView` has had `SetCell` and `SetIcon` since it existed, and these
 * are the same two members for the control that has one column instead of many
 * -- so no column argument, and that is the whole of the difference.
 */
enum { NODE_TEXT, NODE_ICON, NODE_TIP };

static JSValue tree_set_one(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *who = magic == NODE_TEXT ? "SetText"
                    : magic == NODE_TIP  ? "SetTooltip" : "SetIcon";

    if (argc < 2)
        return JS_ThrowTypeError(ctx, "%s(key, %s) needs both", who,
                                 magic == NODE_TEXT || magic == NODE_TIP ? "text" : "name");

    const char *key = JS_ToCString(ctx, argv[0]);
    if (!key)
        return JS_EXCEPTION;

    BtaTreeNode *node = g_hash_table_lookup(tree_index(w), key);
    if (!node) {
        JSValue e = JS_ThrowRangeError(ctx, "%s: there is no node '%s'", who, key);
        JS_FreeCString(ctx, key);
        return e;
    }
    JS_FreeCString(ctx, key);

    const char *value = bta_to_text(ctx, argv[1], who);
    if (!value)
        return JS_EXCEPTION;

    if (magic == NODE_TEXT) {
        g_free(node->text);
        node->text = g_strdup(value);
    } else if (magic == NODE_TIP) {
        g_free(node->tooltip);
        node->tooltip = *value ? g_strdup(value) : NULL;
    } else {
        /* "" takes it off, and a name the theme cannot draw is dropped the same
         * way `Add` drops one -- better no icon than the broken-image glyph. */
        g_free(node->icon);
        node->icon = *value ? g_strdup(value) : NULL;
    }
    JS_FreeCString(ctx, value);

    /* **The row drawn for it, and not the store that holds it.** Telling the
     * store rebuilds the tree's wrappers, which cost the selection (it had to be
     * looked for and put back), opened a node the reader had closed, and made
     * GTK walk every row there is: 8000 nodes renamed took 2.5 s. */
    g_signal_emit(node, node_changed_signal, 0);
    return JS_UNDEFINED;
}

static JSValue tree_clear(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    BtaWidget  *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    /* The roots in one change, and what hangs from them goes with them: emptied
     * branch by branch, each was a change of its own to everything on screen.
     * The index first, which borrows the nodes. */
    tree_land(w);
    bta_select_hold(w, tree_selected_count);
    GtkWidget *focus = bta_list_view_focus_lend(w->inner);

    g_hash_table_remove_all(tree_index(w));
    g_list_store_remove_all(tree_roots(w));
    bta_list_view_focus_back(w->inner, focus);
    bta_select_settle(w, tree_selected_count);
    return JS_UNDEFINED;
}

static JSValue tree_get_key(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    BtaTreeNode *node = selected_node(w);
    return JS_NewString(ctx, node ? node->key : "");
}

static JSValue tree_set_key(JSContext *ctx, JSValueConst this_val, JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *key = bta_to_text(ctx, val, "Key");
    if (!key)
        return JS_EXCEPTION;

    GtkSingleSelection *sel = tree_selection(w);
    if (!*key) {
        gtk_single_selection_set_selected(sel, GTK_INVALID_LIST_POSITION);
        JS_FreeCString(ctx, key);
        return JS_UNDEFINED;
    }

    /* A collapsed node is not in the flattened list at all, so selecting one
     * has to open the way to it first -- otherwise Key would silently do
     * nothing for a node that exists. */
    BtaTreeNode *want = g_hash_table_lookup(tree_index(w), key);
    if (want)
        tree_reveal(w, want, false);

    /* Rows are flattened by the tree model, so the position of a key is only
     * knowable by scanning. */
    GListModel *model = G_LIST_MODEL(gtk_single_selection_get_model(sel));
    guint       n     = g_list_model_get_n_items(model);
    bool        found = false;

    for (guint i = 0; i < n && !found; i++) {
        GtkTreeListRow *row  = g_list_model_get_item(model, i);
        BtaTreeNode    *node = gtk_tree_list_row_get_item(row);

        if (node && !strcmp(node->key, key)) {
            gtk_single_selection_set_selected(sel, i);
            found = true;
        }
        g_clear_object(&node);
        g_object_unref(row);
    }

    JSValue e = found ? JS_UNDEFINED
                      : JS_ThrowRangeError(ctx, "the tree has no '%s'", key);
    JS_FreeCString(ctx, key);
    return e;
}

static JSValue tree_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    BtaTreeNode *node = selected_node(w);
    return JS_NewString(ctx, node ? node->text : "");
}

static JSValue tree_get_count(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewInt32(ctx, (int)g_hash_table_size(tree_index(w)));
}

static JSValue tree_exists(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *key = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (argc > 0 && !key)
        return JS_EXCEPTION;                  /* a conversion that threw stands */
    bool        has = key && g_hash_table_contains(tree_index(w), key);
    JS_FreeCString(ctx, key);
    return JS_NewBool(ctx, has);
}


/* ------------------------------------------------------- expand / collapse */

/*
 * A node is opened by name, like everything else here.  Opening one opens the
 * way to it as well: asking for a node buried under closed ancestors and being
 * handed nothing visible would be a promise half kept.
 */
static JSValue tree_expand(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *key = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!key)
        return JS_ThrowTypeError(ctx, "ExpandNode(key) expects a key");

    BtaTreeNode *node = g_hash_table_lookup(tree_index(w), key);
    if (!node) {
        JSValue e = JS_ThrowRangeError(ctx, "the tree has no '%s'", key);
        JS_FreeCString(ctx, key);
        return e;
    }
    JS_FreeCString(ctx, key);

    bta_select_hold(w, tree_selected_count);
    if (magic)
        tree_reveal(w, node, true);
    else {
        GtkWidget *focus = bta_list_view_focus_lend(w->inner);

        tree_set_expanded(w, node, false);
        bta_list_view_focus_back(w->inner, focus);
    }
    bta_select_settle(w, tree_selected_count);
    return JS_UNDEFINED;
}

static JSValue tree_expanded(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    const char *key = argc > 0 ? JS_ToCString(ctx, argv[0]) : NULL;
    if (!key)
        return JS_ThrowTypeError(ctx, "Expanded(key) expects a key");

    BtaTreeNode *node = g_hash_table_lookup(tree_index(w), key);
    JS_FreeCString(ctx, key);

    /* A node whose ancestors are closed has no row, and answering false for it
     * is the honest reading: nothing under it is on screen. */
    GtkTreeListRow *row = node ? tree_row_of(w, node) : NULL;
    bool            on  = row && gtk_tree_list_row_get_expanded(row);

    g_clear_object(&row);
    return JS_NewBool(ctx, on);
}

/* Every node, opened or closed. Collapsing walks the rows as they are at each
 * step: closing one takes its descendants out of the model, so the next
 * position is its next sibling, and the count is asked again. */
static JSValue tree_expand_all(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv, int magic)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    if (magic) {
        GHashTableIter it;
        gpointer       key, value;

        g_hash_table_iter_init(&it, tree_index(w));
        while (g_hash_table_iter_next(&it, &key, &value))
            tree_reveal(w, value, true);
        return JS_UNDEFINED;
    }

    bta_select_hold(w, tree_selected_count);
    GListModel *model = G_LIST_MODEL(tree_model(w));
    GtkWidget  *focus = bta_list_view_focus_lend(w->inner);

    for (guint i = 0; i < g_list_model_get_n_items(model); i++) {
        GtkTreeListRow *row = g_list_model_get_item(model, i);

        if (row && gtk_tree_list_row_get_expanded(row))
            gtk_tree_list_row_set_expanded(row, FALSE);
        g_clear_object(&row);
    }
    bta_list_view_focus_back(w->inner, focus);
    bta_select_settle(w, tree_selected_count);
    return JS_UNDEFINED;
}

/*
 * `ActivateOnSingleClick` and `Activate([index])` -- the two members the four
 * lists share and this one was missing.
 *
 * A `GtkListView` raises `activate` on a double click, or on one when told to;
 * the property is GTK's own, and the verb is what a double click does without
 * one. With no argument it is the row already selected, which is what Enter
 * does; with one, that visible position, because a click lands on a position
 * and not on a key.
 */
static JSValue tree_get_single_click(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, gtk_list_view_get_single_click_activate(
                               GTK_LIST_VIEW(w->inner)));
}

static JSValue tree_set_single_click(JSContext *ctx, JSValueConst this_val,
                                     JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(w->inner), on);
    return JS_UNDEFINED;
}

static JSValue tree_activate(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    GtkSelectionModel *sel = GTK_SELECTION_MODEL(tree_selection(w));
    guint              n   = g_list_model_get_n_items(G_LIST_MODEL(sel));
    int32_t            index = -1;

    if (argc > 0 && !JS_IsUndefined(argv[0])) {
        if (!bta_to_int(ctx, argv[0], "Activate", &index))
            return JS_EXCEPTION;
    } else {
        for (guint i = 0; i < n; i++) {
            if (gtk_selection_model_is_selected(sel, i)) {
                index = (int32_t)i;
                break;
            }
        }
    }

    /* Nothing there is nothing to choose, and not an error: a list one has not
     * selected in yet is an ordinary state -- so it answers `false`. */
    if (index < 0 || (guint)index >= n)
        return JS_NewBool(ctx, false);

    gtk_selection_model_select_item(sel, (guint)index, TRUE);
    g_signal_emit_by_name(w->inner, "activate", (guint)index);
    return JS_NewBool(ctx, true);
}

/*
 * `Reveal(index)` -- that visible row into view, with the minimum scrolling it
 * takes. `gtk_list_view_scroll_to` is 4.12 and the floor is 4.10, so the older
 * GTK gets the action the function wraps; it is the same code underneath.
 */
static JSValue tree_reveal_row(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int32_t index;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Reveal(index) needs a row index");
    if (!bta_to_int(ctx, argv[0], "Reveal", &index))
        return JS_EXCEPTION;

    GtkSelectionModel *sel = GTK_SELECTION_MODEL(tree_selection(w));
    guint              n   = g_list_model_get_n_items(G_LIST_MODEL(sel));

    if (index < 0 || (guint)index >= n)
        return JS_NewBool(ctx, false);

#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_list_view_scroll_to(GTK_LIST_VIEW(w->inner), (guint)index,
                            GTK_LIST_SCROLL_NONE, NULL);
#else
    gtk_widget_activate_action(w->inner, "list.scroll-to-item", "u",
                               (guint)index);
#endif
    return JS_NewBool(ctx, true);
}

static JSValue tree_get_autoexpand(JSContext *ctx, JSValueConst this_val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, tree_autoexpands(w));
}

static JSValue tree_set_autoexpand(JSContext *ctx, JSValueConst this_val,
                                   JSValueConst val)
{
    BtaWidget *w = bta_this(ctx, this_val);
    if (!w)
        return JS_EXCEPTION;

    int on = JS_ToBool(ctx, val);
    if (on < 0)
        return JS_EXCEPTION;

    g_object_set_data(G_OBJECT(w->inner), AUTOEXPAND_KEY,
                      on ? GINT_TO_POINTER(1) : NULL);
    gtk_tree_list_model_set_autoexpand(tree_model(w), on != 0);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry tree_props[] = {
    /* Key -> string
     *   the selected node's key, `""` for none. Assigning selects that node,
     *   **opening the way to it**, and raises `Select`. Keys are yours to
     *   choose — a path, an id
     */
    JS_CGETSET_DEF("Key",   tree_get_key,   tree_set_key),
    /* Text
     *   the words of the selected node, `""` when nothing is selected
     */
    JS_CGETSET_DEF("Text",  tree_get_text,  NULL),
    /* Count
     *   how many nodes there are, **at every level**, open or closed
     */
    JS_CGETSET_DEF("Count", tree_get_count, NULL),
    /* Add(key, text, [parentKey], [icon])
     *   a node. `key` is yours to choose and must be unique in this tree; an
     *   empty `parentKey`, or none, is a root. A number is as good as its text for
     *   all three, so a database's `id` serves as it is. `icon` is a name from the theme, and one
     *   the theme lacks is dropped rather than drawn as a hole
     */
    JS_CFUNC_DEF("Add",    4, tree_add),
    /* Clear()
     *   empties the whole tree
     */
    JS_CFUNC_DEF("Clear",  0, tree_clear),
    /* RemoveNode(key)
     *   takes that node out **and the subtree with it** — a node whose parent
     *   is gone is not something this control can show
     */
    JS_CFUNC_DEF("RemoveNode", 1, tree_remove),
    /* SetText(key, text)
     *   renames a node, keeping it where it is — and keeping the selection on
     *   it. **Translated**
     */
    JS_CFUNC_MAGIC_DEF("SetText", 2, tree_set_one, NODE_TEXT),
    /* SetIcon(key, name)
     *   its icon, or `""` for none. One column, so no column argument —
     *   otherwise it is `TableView`'s
     */
    JS_CFUNC_MAGIC_DEF("SetIcon", 2, tree_set_one, NODE_ICON),
    /* SetTooltip(key, text)
     *   what resting the pointer on that row says, or `""` for nothing. For
     *   what the label cannot hold — a full path under a file's name. **Not
     *   translated**: it is yours to say in the language you mean
     */
    JS_CFUNC_MAGIC_DEF("SetTooltip", 2, tree_set_one, NODE_TIP),
    /* Exists(key)
     *   whether that node is there. The question you ask *before* you know,
     *   so it answers rather than throwing
     */
    JS_CFUNC_DEF("Exists", 1, tree_exists),
    /* AutoExpand -> boolean
     *   open a node as it arrives, and again when it gains a child after
     *   being closed by hand. Default `true`. A node with nothing under it
     *   reads as open too, which hides nothing and is what turns the arrow
     *   off. `TableView`'s is the same mechanism and answers the same
     */
    JS_CGETSET_DEF("AutoExpand", tree_get_autoexpand, tree_set_autoexpand),
    /* ActivateOnSingleClick -> boolean
     *   raise `Activate` on one click instead of two. Default `false`
     */
    JS_CGETSET_DEF("ActivateOnSingleClick",
                   tree_get_single_click, tree_set_single_click),
    /* Activate([index])
     *   raises `Activate` for that visible position, as a double click would;
     *   the selected row with no argument. Answers whether there was one
     */
    JS_CFUNC_DEF("Activate", 1, tree_activate),
    /* Reveal(index)
     *   brings that visible row into view with the least scrolling it takes,
     *   and answers whether there was one. The index is a visible position,
     *   like `Activate`'s
     */
    JS_CFUNC_DEF("Reveal",   1, tree_reveal_row),
    /* Not "Expand": Widget already has one, the boolean that decides who
     * absorbs slack in a box.  A method of that name would shadow it on the
     * prototype and then be shadowed right back the moment a .form set the
     * layout property on the instance -- which is how this was found. */
    /* ExpandNode(key)
     *   opens it, **and the way to it**: a node only exists on screen once
     *   its ancestors are open. Not `Expand`, which is `Widget`'s layout
     *   property
     */
    JS_CFUNC_MAGIC_DEF("ExpandNode",   1, tree_expand,     1),
    /* CollapseNode(key)
     *   closes it
     */
    JS_CFUNC_MAGIC_DEF("CollapseNode", 1, tree_expand,     0),
    /* Expanded(key)
     *   whether it is open
     */
    JS_CFUNC_DEF("Expanded",          1, tree_expanded),
    /* ExpandAll()
     *   opens every node
     */
    JS_CFUNC_MAGIC_DEF("ExpandAll",   0, tree_expand_all, 1),
    /* CollapseAll()
     *   closes every node
     */
    JS_CFUNC_MAGIC_DEF("CollapseAll", 0, tree_expand_all, 0),
};

void bta_tree_register(void)
{
    const BtaClass rows[] = {
        /* Select()
         *   the selection moved — by the user, by an assignment, or because
         *   what was selected is no longer visible or no longer there. Ask `Key` or `Text` for
         *   what it is now
         */
        /* Activate()
         *   a double click on a node, or Enter on it: the gesture for *open
         *   this one*
         */
        BTA_CLASS("TreeView", "Control", build_tree, tree_props, false, "Select,Activate"),
    };
    bta_register_classes(rows, (int)G_N_ELEMENTS(rows));
}
