/*
 * Xml -- XML as a **document**, at JSON's level.
 *
 * ## Why this is a DOM and not a value mapping
 *
 * JSON and JavaScript are the same value model -- object, list, scalar -- which
 * is the whole reason `JSON.parse` can answer one and `Record.Serialize` can
 * write one. XML is a different model: attributes, order (an MSPDI schema is an
 * `xsd:sequence`), namespaces and mixed content are structure that no plain
 * object has somewhere to keep, so a value mapping has to decide arbitrarily
 * what an attribute is and where an element went.
 *
 * So the C is a document: parse, walk, edit, write. The mapping from a
 * `Record` onto an element is a *declaration* and lives in `rad.js`, beside
 * `Table` and for the same reason -- a record's values are in a private bag
 * scoped to `Record`. See docs/plans/xml-plan.md.
 *
 * ## The three things worth knowing before reading
 *
 * **A node wrapper holds a tree, not a document.** A parsed file, a value from
 * `Xml.Element(name)` and a `Copy()` are all a tree: a `xmlDocPtr` for the
 * first, a detached root for the others. Wrappers reference the tree, the tree
 * is reference counted, and it frees itself when the last wrapper dies -- so a
 * `Children` array that outlives its document still reads valid memory.
 *
 * **A removed subtree is orphaned, not freed.** `Remove()`, and a `Text`
 * assignment that replaces children, unlink the nodes into the tree's orphan
 * list: a wrapper somebody is still holding keeps answering, and the tree frees
 * them when it dies. Freeing them there and then would leave the next read of a
 * `Children` entry as use-after-free, which is the trap this repository keeps
 * writing down.
 *
 * **A node from another tree is copied in, never moved.** Moving a subtree
 * between documents would have to repoint every wrapper under it, and a wrapper
 * that was not repointed is a dangling pointer. `Add` copies across trees and
 * answers the node that is in *this* tree; within one tree it moves, as a DOM
 * does. The rule the record mapper uses is `const el = parent.Add(Xml.Element("X"))`.
 *
 * ## Security, and it is a negative
 *
 * Parsed with `XML_PARSE_NONET` and without `NOENT`/`DTDLOAD`/`HUGE`: external
 * entities, a billion laughs and a 2 GB text node are not configurations to get
 * right, they are things this parser does not do. `NOERROR`/`NOWARNING` keep
 * libxml2's default handler from printing to stderr, so the only thing a bad
 * document does is throw with its line and column.
 *
 * Optional at build time, the sqlite mould: without libxml2 `Xml` still exists,
 * `Available` is false, and the verbs refuse with a sentence rather than a
 * class that is not there.
 */
#include "bta.h"

#include <limits.h>
#include <string.h>

#ifdef BTA_HAVE_LIBXML

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlschemas.h>

/* --------------------------------------------------------------------- trees */

/*
 * One document or one detached root, with everything that points at it.
 *
 * `doc` and `root` are two spellings of "the tree this belongs to": a parsed
 * document has the first, a value built by `Xml.Element` or `Copy` has the
 * second. `orphans` is where `Remove()` puts a subtree -- unlinked from the
 * tree but still referenced by wrappers -- and the whole list is freed when the
 * last wrapper lets the tree go.
 */
typedef struct {
    xmlDocPtr  doc;
    xmlNodePtr root;
    GList     *orphans;
    int        refs;
} BtaXmlTree;

typedef struct {
    BtaXmlTree *tree;
    xmlNodePtr  node;   /* NULL once the node was removed */
} BtaXmlNode;

static JSClassID bta_xml_doc_class_id;
static JSClassID bta_xml_node_class_id;
static JSClassID bta_xml_schema_class_id;

static BtaXmlTree *xml_tree_doc(xmlDocPtr doc)
{
    BtaXmlTree *t = g_new0(BtaXmlTree, 1);

    t->doc  = doc;
    t->refs = 1;
    return t;
}

static BtaXmlTree *xml_tree_root(xmlNodePtr root)
{
    BtaXmlTree *t = g_new0(BtaXmlTree, 1);

    t->root = root;
    t->refs = 1;
    return t;
}

static void xml_free_node(gpointer node)
{
    xmlFreeNode((xmlNodePtr)node);
}

static void xml_tree_unref(JSRuntime *rt, BtaXmlTree *t)
{
    if (!t || --t->refs > 0)
        return;

    if (t->orphans)
        g_list_free_full(t->orphans, xml_free_node);
    if (t->doc)
        xmlFreeDoc(t->doc);
    else if (t->root)
        xmlFreeNode(t->root);
    g_free(t);
}

static void xml_tree_ref(BtaXmlTree *t)
{
    t->refs++;
}

/*
 * The two doors of the orphan list, and the invariant they keep: a node is on
 * it **at most once**, and **only while it has no parent**. Either half broken
 * is a double free at teardown -- once from the list and once from wherever
 * else the node is reachable -- and both were reachable, because wrappers are
 * not unique: two `Find`s of one element are two wrappers, so the second
 * `Remove()` found a node the first had already orphaned, and a wrapper kept
 * over a `Text` assignment could `Add` its orphan back into the tree.
 */
static void xml_orphan(BtaXmlTree *t, xmlNodePtr node)
{
    if (!g_list_find(t->orphans, node))
        t->orphans = g_list_prepend(t->orphans, node);
}

static void xml_adopt(BtaXmlTree *t, xmlNodePtr node)
{
    t->orphans = g_list_remove(t->orphans, node);
}

static void xml_doc_finalizer(JSRuntime *rt, JSValue val)
{
    BtaXmlTree *t = JS_GetOpaque(val, bta_xml_doc_class_id);

    if (t)
        xml_tree_unref(rt, t);
}

static void xml_node_finalizer(JSRuntime *rt, JSValue val)
{
    BtaXmlNode *n = JS_GetOpaque(val, bta_xml_node_class_id);

    if (!n)
        return;
    if (n->tree)
        xml_tree_unref(rt, n->tree);
    js_free_rt(rt, n);
}

static const JSClassDef xml_doc_class = {
    "XmlDocument",
    .finalizer = xml_doc_finalizer,
};

static const JSClassDef xml_node_class = {
    "XmlNode",
    .finalizer = xml_node_finalizer,
};

/* --------------------------------------------------------------- wrappers */

/* Takes over the tree's first reference -- the caller built it and owns it. */
static JSValue xml_doc_new(JSContext *ctx, BtaXmlTree *t)
{
    JSValue proto = JS_GetClassProto(ctx, bta_xml_doc_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, bta_xml_doc_class_id);

    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        xml_tree_unref(JS_GetRuntime(ctx), t);
        return obj;
    }
    JS_SetOpaque(obj, t);
    return obj;
}

/*
 * `owns` is the difference between the two callers: a wrapper around a node
 * that is already in a tree borrows that tree, and one around a node just built
 * hands its own reference over.
 */
static JSValue xml_node_new(JSContext *ctx, BtaXmlTree *t, xmlNodePtr node,
                            bool owns)
{
    JSValue proto = JS_GetClassProto(ctx, bta_xml_node_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, bta_xml_node_class_id);

    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        if (owns)
            xml_tree_unref(JS_GetRuntime(ctx), t);
        return obj;
    }

    BtaXmlNode *n = js_mallocz(ctx, sizeof *n);
    if (!n) {
        if (owns)
            xml_tree_unref(JS_GetRuntime(ctx), t);
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }

    n->tree = t;
    n->node = node;
    if (!owns)
        xml_tree_ref(t);
    JS_SetOpaque(obj, n);
    return obj;
}

/* ---------------------------------------------------------------- helpers */

static const int XML_FLAGS = XML_PARSE_NONET | XML_PARSE_NOBLANKS |
                             XML_PARSE_NOERROR | XML_PARSE_NOWARNING;

/*
 * Whether a string can be written as an element name.
 *
 * Stricter than "no spaces in it" on purpose: `xmlNewNode` accepts anything and
 * the serialiser will happily write `<1 a>`, which is a document no parser can
 * read back -- a refusal at the call, where the programmer can see it, and not
 * a file that fails somewhere else. A byte past ASCII is left alone, because
 * Unicode names are legal XML and this is not a Unicode table.
 *
 * `:` is refused: a name here is a local name, and a prefix is what
 * `SetNamespace` is for. Matching by local name is the rest of the API, so a
 * node whose `Name` carried a colon would be findable by a name nothing else
 * accepted.
 */
static bool xml_name_ok(const char *s)
{
    if (!s || !*s)
        return false;

    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c     = *p;
        bool          first = p == (const unsigned char *)s;

        if (c >= 0x80)
            continue;
        if (c == '_')
            continue;
        if (c >= 'A' && c <= 'Z')
            continue;
        if (c >= 'a' && c <= 'z')
            continue;
        if (!first && c >= '0' && c <= '9')
            continue;
        if (!first && (c == '-' || c == '.'))
            continue;
        return false;
    }
    return true;
}

/*
 * Whether text can be in an XML document, and where it cannot.
 *
 * **libxml2 writes whatever it is given and refuses it when it reads it back.**
 * Measured: a `U+0001` assigned to `Text` or to an attribute came out of
 * `Stringify` as the raw byte, and `Xml.Parse` of that output answered *PCDATA
 * invalid Char value 1* -- this API writing a document it could not read. A lone
 * surrogate (half a pair, which a JavaScript string may hold) came out as bytes
 * that are not UTF-8 at all, refused the same way; and a NUL **cut the text short
 * in silence**: `"a\u0000b"` was written as `a`. So every door text enters by
 * asks this first: XML 1.0's `Char` -- tab, newline, return, and everything from a
 * space up except the surrogates and U+FFFE/U+FFFF -- and nothing else. A refusal
 * and not a silent drop, because which characters an application may lose is the
 * application's decision (`examples/clients`' `Excel.js` makes it for a pasted
 * control character in a name); the runtime's is only that what it writes it can
 * read.
 *
 * `len` is the length `JS_ToCStringLen` answered, which is what makes a NUL
 * visible at all. A sentence for the caller to free, or NULL.
 */
static char *xml_text_problem(const char *s, size_t len)
{
    const char *p   = s;
    const char *end = s + len;
    long        at  = 1;

    while (p < end) {
        /* Before decoding: GLib answers a NUL as *invalid*, which would name the
         * wrong problem. */
        if (*p == '\0')
            return g_strdup_printf("character %ld is U+0000, which XML cannot carry "
                                   "-- and which would have cut the text short", at);

        gunichar c = g_utf8_get_char_validated(p, end - p);

        if (c == (gunichar)-1 || c == (gunichar)-2)
            return g_strdup_printf("character %ld is not valid text -- half of a "
                                   "surrogate pair, most likely", at);

        bool ok = c == 0x9 || c == 0xA || c == 0xD ||
                  (c >= 0x20 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD) ||
                  (c >= 0x10000 && c <= 0x10FFFF);

        if (!ok)
            return g_strdup_printf("character %ld is U+%04X, which XML cannot carry "
                                   "-- a document holding it could not be read back",
                                   at, (unsigned)c);
        p = g_utf8_next_char(p);
        at++;
    }
    return NULL;
}

/* The same, as a thrown TypeError naming the verb. False when it threw. */
static bool xml_text_ok(JSContext *ctx, const char *s, size_t len, const char *who)
{
    char *why = xml_text_problem(s, len);

    if (!why)
        return true;
    JS_ThrowTypeError(ctx, "%s: %s", who, why);
    g_free(why);
    return false;
}

/*
 * The nearest declaration of `prefix` (NULL for the default namespace) on `node`
 * or above it.
 *
 * Walked by hand rather than with `xmlSearchNs`, because what is asked here has to
 * work in a **detached** tree -- an `Xml.Element` and what was added to it, which
 * has no document -- and the old search was skipped there for want of one. That is
 * what made `SetNamespace` on a child of a detached root write a second
 * `xmlns="..."` on the child, measured, beside the one in reach.
 */
static xmlNsPtr xml_ns_in_scope(xmlNodePtr node, const char *prefix)
{
    for (xmlNodePtr at = node; at && at->type == XML_ELEMENT_NODE; at = at->parent)
        for (xmlNsPtr d = at->nsDef; d; d = d->next) {
            bool same = prefix ? d->prefix && !strcmp((const char *)d->prefix, prefix)
                               : !d->prefix;
            if (same)
                return d;
        }
    return NULL;
}

/* `xml:` is built into every document: always in scope, and never declared. */
static bool xml_ns_builtin(const xmlNs *ns)
{
    return ns->prefix && !strcmp((const char *)ns->prefix, "xml");
}

/* The nearest declaration of `uri` with a prefix, that nothing nearer took over. */
static xmlNsPtr xml_ns_prefixed(xmlNodePtr node, const char *uri)
{
    for (xmlNodePtr at = node; at && at->type == XML_ELEMENT_NODE; at = at->parent)
        for (xmlNsPtr d = at->nsDef; d; d = d->next)
            if (d->prefix && d->href && !strcmp((const char *)d->href, uri) &&
                xml_ns_in_scope(node, (const char *)d->prefix) == d)
                return d;
    return NULL;
}

/*
 * What this element, or one of its attributes, spells the namespace `href` with:
 * the declaration to point at, written on `node` when none in reach will do.
 *
 * `prefix` is the spelling it had, and is kept wherever it can be. An attribute
 * needs one -- a default declaration does not apply to attributes -- and may not
 * take the prefix over when it is bound to something else here, since the element
 * itself may be using it; then another prefix in reach serves, or an invented one
 * (`ns1`), which is also the way out for an element that declares its own prefix as
 * something else.
 */
static xmlNsPtr xml_ns_for(xmlNodePtr node, const xmlChar *href,
                           const xmlChar *prefix, bool attribute)
{
    if (prefix || !attribute) {
        xmlNsPtr d = xml_ns_in_scope(node, (const char *)prefix);

        if (d && d->href && xmlStrEqual(d->href, href))
            return d;
        if (!d || !attribute) {
            /* NULL when this very element declares the prefix as another URI. */
            xmlNsPtr made = xmlNewNs(node, href, prefix);

            if (made)
                return made;
        }
    }

    xmlNsPtr d = xml_ns_prefixed(node, (const char *)href);

    if (d)
        return d;

    char name[32];
    for (int i = 1; ; i++) {
        g_snprintf(name, sizeof name, "ns%d", i);
        if (!xml_ns_in_scope(node, name))
            return xmlNewNs(node, href, BAD_CAST name);
    }
}

/*
 * Makes a subtree say in the text what it says in the tree, after it was placed or
 * after a declaration was put over it. **libxml2 writes a prefix and never looks
 * whether it is declared where it is written**, and a node's `ns` is a pointer to
 * the declaration it was *parsed* under, wherever the node is now. Measured:
 *
 * - `<x:k/>` moved out of the element declaring `x` was written with nobody
 *   declaring it, and read back as an element *named* `x:k` -- `Find("k")` null;
 * - moved under another binding of `x`, or another default namespace, it was read
 *   as belonging to that one;
 * - a namespace set on an element did the same to the children already there.
 *
 * So each element and attribute is pointed at a declaration in reach that means the
 * same, and one is written where there is none. A document whose declarations are
 * all in reach is left exactly as it was.
 *
 * An element with **no** namespace under a default one takes it, and so does every
 * element under it that has none, because that is what the text will say: a bare
 * `<row>` is in the parent's default namespace to every reader. Writing a child
 * *meant* to have none there would need `xmlns=""`, which is written only for one
 * that was put out of every namespace by `SetNamespace("")`. An empty default
 * declaration in scope means "none" and is left alone.
 *
 * Parents first, since a child may use what its parent has just declared. What this
 * cannot see is a prefix inside a *value* (`xsi:type="x:Kind"`).
 */
static void xml_settle_ns(xmlNodePtr node)
{
    if (!node || node->type != XML_ELEMENT_NODE)
        return;

    if (!node->ns) {
        xmlNsPtr d = xml_ns_in_scope(node, NULL);

        if (d && d->href && *d->href)
            node->ns = d;
    } else if (!node->ns->href || !*node->ns->href) {
        xmlNsPtr d = xml_ns_in_scope(node, NULL);

        node->ns = d ? xml_ns_for(node, BAD_CAST "", NULL, false) : NULL;
    } else if (!xml_ns_builtin(node->ns)) {
        node->ns = xml_ns_for(node, node->ns->href, node->ns->prefix, false);
    }

    for (xmlAttrPtr a = node->properties; a; a = a->next)
        if (a->ns && a->ns->href && !xml_ns_builtin(a->ns))
            a->ns = xml_ns_for(node, a->ns->href, a->ns->prefix, true);

    for (xmlNodePtr c = node->children; c; c = c->next)
        xml_settle_ns(c);
}

/*
 * A copy of `node` in `doc` (NULL for a detached one), or NULL.
 *
 * libxml2 declares on the copy what the original had in reach. A node that was
 * removed and is still answered for has out of reach what its old place declared:
 * its attributes came out with no namespace, two of them as one written twice. So
 * the removed piece is settled first; what is in a tree already is.
 */
static xmlNodePtr xml_copy_out(BtaXmlTree *t, xmlNodePtr node, xmlDocPtr doc)
{
    xmlNodePtr top = node;

    while (top->parent && top->parent->type == XML_ELEMENT_NODE)
        top = top->parent;
    if (!top->parent && top != t->root)   /* a root has a document, or is `root` */
        xml_settle_ns(top);
    return xmlDocCopyNode(node, doc, 1);
}

/*
 * Whether `prefix` can be bound to `uri`, asked by the two verbs that bind one.
 * False when it threw.
 */
static bool xml_prefix_ok(JSContext *ctx, const char *uri, const char *prefix,
                          const char *who)
{
    if (!xml_name_ok(prefix))
        JS_ThrowTypeError(ctx, "%s: '%s' is not a prefix (a name, with no colon)",
                          who, prefix);
    else if (!g_ascii_strcasecmp(prefix, "xml") || !g_ascii_strcasecmp(prefix, "xmlns"))
        JS_ThrowTypeError(ctx, "%s: '%s' is reserved by XML itself", who, prefix);
    else if (!*uri)
        JS_ThrowTypeError(ctx, "%s: a prefix cannot be bound to an empty URI", who);
    else
        return true;
    return false;
}

static JSValue xml_throw_last(JSContext *ctx)
{
    const xmlError *e = xmlGetLastError();

    if (!e || !e->message)
        return JS_ThrowSyntaxError(ctx, "the XML could not be parsed");

    char *msg = g_strdup(e->message);
    g_strchomp(msg);

    JSValue out;
    if (e->line > 0)
        out = JS_ThrowSyntaxError(ctx, "%d:%d: %s", e->line, e->int2, msg);
    else
        out = JS_ThrowSyntaxError(ctx, "%s", msg);
    g_free(msg);
    return out;
}

static JSValue xml_doc_dump(JSContext *ctx, xmlDocPtr doc)
{
    xmlChar *mem  = NULL;
    int      size = 0;

    xmlDocDumpFormatMemoryEnc(doc, &mem, &size, "UTF-8", 1);
    if (!mem)
        return JS_ThrowPlainError(ctx, "Xml.Stringify: the document could "
                                       "not be written");

    JSValue out;
    if (size > 0 && mem[size - 1] == '\n') {
        out = JS_NewStringLen(ctx, (const char *)mem, size);
    } else {
        /* One canonical shape, the same bargain `File.SaveJson` makes: indented
         * by two, ending in a newline. */
        char *joined = g_strconcat((const char *)mem, "\n", NULL);

        out = JS_NewString(ctx, joined);
        g_free(joined);
    }
    xmlFree(mem);
    return out;
}

static BtaXmlNode *node_this(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = JS_GetOpaque(this_val, bta_xml_node_class_id);

    if (!n || !n->node) {
        JS_ThrowTypeError(ctx, "this node is no longer in a document");
        return NULL;
    }
    return n;
}

static xmlNodePtr nth_element(xmlNodePtr parent, int index)
{
    int i = 0;

    for (xmlNodePtr c = parent->children; c; c = c->next) {
        if (c->type != XML_ELEMENT_NODE)
            continue;
        if (i == index)
            return c;
        i++;
    }
    return NULL;
}

static bool xml_is_inside(xmlNodePtr node, xmlNodePtr ancestor)
{
    for (xmlNodePtr p = node; p; p = p->parent)
        if (p == ancestor)
            return true;
    return false;
}

/*
 * Puts `node` at `index` among the parent's element children, -1 for the end.
 * The node must already belong to the parent's tree (or have been copied into
 * it), which is what `xml_place_child` below decides.
 */
static void xml_place(xmlNodePtr parent, int index, xmlNodePtr node)
{
    xmlNodePtr before = index >= 0 ? nth_element(parent, index) : NULL;

    /* Asking for the place a node already occupies is an answer, and not
     * `xmlAddPrevSibling(node, node)` -- which the record mapper asks for every
     * item that is already in order. */
    if (before == node)
        return;
    if (before)
        xmlAddPrevSibling(before, node);
    else {
        /* `xmlAddPrevSibling` unlinks what it moves and `xmlAddChild` is not
         * promised to in every libxml2 this builds against, so a node moved
         * to the end leaves its old place first. */
        xmlUnlinkNode(node);
        xmlAddChild(parent, node);
    }
}

/*
 * The one road a child comes in by, and the rule from this file's head: the
 * same tree moves, another tree copies, and the wrapper that comes back is
 * always the one in the parent's tree.
 */
static JSValue xml_place_child(JSContext *ctx, BtaXmlNode *parent,
                               int index, JSValueConst value)
{
    if (JS_IsString(value)) {
        size_t      len  = 0;
        const char *name = JS_ToCStringLen(ctx, &len, value);

        if (!name)
            return JS_EXCEPTION;
        if (!xml_name_ok(name)) {
            JSValue e = JS_ThrowTypeError(ctx, "Add: '%s' is not an XML "
                                               "element name", name);
            JS_FreeCString(ctx, name);
            return e;
        }

        xmlNodePtr el = xmlNewNode(NULL, BAD_CAST name);
        JS_FreeCString(ctx, name);
        if (!el)
            return JS_EXCEPTION;

        /* The new element belongs to the detached half of the tree, so it takes
         * the parent's document if it has one. */
        if (parent->tree->doc)
            xmlSetTreeDoc(el, parent->tree->doc);
        xml_place(parent->node, index, el);
        xml_settle_ns(el);

        JSValue w = xml_node_new(ctx, parent->tree, el, false);
        if (JS_IsException(w)) {
            xmlUnlinkNode(el);
            xmlFreeNode(el);
        }
        return w;
    }

    BtaXmlNode *child = JS_GetOpaque(value, bta_xml_node_class_id);
    if (!child)
        return JS_ThrowTypeError(ctx, "Add: expected a node or an element name");
    if (!child->node)
        return JS_ThrowTypeError(ctx, "Add: that node was removed");
    if (xml_is_inside(parent->node, child->node))
        return JS_ThrowTypeError(ctx, "Add: a node cannot contain itself");

    if (child->tree == parent->tree) {
        /* A node coming back from the orphan list leaves it, or it would be
         * freed as an orphan and again with whatever it now sits in.  And the
         * root of a detached tree can only be moved under one of its orphans
         * -- everything else is inside it -- so it stops being the root, the
         * same answer `Remove()` gives. */
        xml_adopt(child->tree, child->node);
        if (child->tree->root == child->node)
            child->tree->root = NULL;
        xml_place(parent->node, index, child->node);
        xml_settle_ns(child->node);
        return JS_DupValue(ctx, value);
    }

    xmlNodePtr copy = xml_copy_out(child->tree, child->node, parent->tree->doc);
    if (!copy)
        return JS_EXCEPTION;
    if (parent->tree->doc)
        xmlSetTreeDoc(copy, parent->tree->doc);
    xml_place(parent->node, index, copy);
    xml_settle_ns(copy);

    JSValue w = xml_node_new(ctx, parent->tree, copy, false);
    if (JS_IsException(w)) {
        xmlUnlinkNode(copy);
        xmlFreeNode(copy);
    }
    return w;
}

/* ------------------------------------------------------------- Xml.Parse */

static JSValue xml_doc_from_memory(JSContext *ctx, const char *data, size_t len)
{
    if (len > (size_t)INT_MAX)
        return JS_ThrowRangeError(ctx, "Xml: %zu bytes is more than XML can be "
                                       "read in one piece", len);

    xmlResetLastError();
    xmlDocPtr doc = xmlReadMemory(data, (int)len, NULL, NULL, XML_FLAGS);

    if (!doc)
        return xml_throw_last(ctx);
    return xml_doc_new(ctx, xml_tree_doc(doc));
}

/* Parse(text) */
static JSValue xml_parse(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "Xml.Parse(text) expects text");

    size_t      len = 0;
    const char *s   = JS_ToCStringLen(ctx, &len, argv[0]);

    if (!s)
        return JS_EXCEPTION;

    JSValue out = xml_doc_from_memory(ctx, s, len);
    JS_FreeCString(ctx, s);
    return out;
}

/* ParseBytes(bytes) */
static JSValue xml_parse_bytes(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    size_t            len  = 0;
    const uint8_t    *data = argc >= 1 ? bta_bytes_get(argv[0], &len) : NULL;

    if (!data)
        return JS_ThrowTypeError(ctx, "Xml.ParseBytes(bytes) expects a Bytes");
    return xml_doc_from_memory(ctx, (const char *)data, len);
}

/* Stringify(node) -- a document or an element, canonical either way. */
static JSValue xml_stringify(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Xml.Stringify(node) expects a document "
                                      "or an element");

    BtaXmlTree *t = JS_GetOpaque(argv[0], bta_xml_doc_class_id);
    if (t)
        return xml_doc_dump(ctx, t->doc);

    BtaXmlNode *n = JS_GetOpaque(argv[0], bta_xml_node_class_id);
    if (!n || !n->node)
        return JS_ThrowTypeError(ctx, "Xml.Stringify(node) expects a document "
                                      "or an element");

    /* A detached element is written by copying it into a document of its own:
     * the declaration is part of the canonical shape, and a node has none. */
    xmlDocPtr  tmp  = xmlNewDoc(BAD_CAST "1.0");
    xmlNodePtr copy = xml_copy_out(n->tree, n->node, tmp);

    if (!copy) {
        xmlFreeDoc(tmp);
        return JS_EXCEPTION;
    }
    xmlDocSetRootElement(tmp, copy);

    JSValue out = xml_doc_dump(ctx, tmp);
    xmlFreeDoc(tmp);
    return out;
}

/* Element(name) -- a detached element, the building block. */
static JSValue xml_element(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "Xml.Element(name) expects a name");

    size_t      len  = 0;
    const char *name = JS_ToCStringLen(ctx, &len, argv[0]);

    if (!name)
        return JS_EXCEPTION;

    if (!xml_name_ok(name)) {
        JSValue e = JS_ThrowTypeError(ctx, "Xml.Element: '%s' is not an XML "
                                           "element name", name);
        JS_FreeCString(ctx, name);
        return e;
    }

    xmlNodePtr el = xmlNewNode(NULL, BAD_CAST name);
    JS_FreeCString(ctx, name);
    if (!el)
        return JS_EXCEPTION;
    return xml_node_new(ctx, xml_tree_root(el), el, true);
}

/*
 * IsEmpty -- nothing inside at all: no element, no text, no comment, no
 * processing instruction. Attributes do not count, so `<r a="1"/>` is empty.
 *
 * It is a question `Children` and `Text` cannot answer together, and the pair
 * they give is wrong on a document that has a comment: `<r><!--c--></r>` reads
 * as no children and no text, so an emptiness test called it a leaf with the
 * value `""` -- and the record mapper, deciding that an emptied list takes its
 * wrapper out, deleted the comment (`ISSUE-xml-comment-only-element`).
 */
static JSValue xml_node_get_empty(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = node_this(ctx, this_val);

    if (!n)
        return JS_EXCEPTION;
    return JS_NewBool(ctx, n->node->children == NULL);
}

/* Comments -> string[]
 *   the text of the comments directly under this element, in order -- the
 *   content `Text` cannot carry, for the walk that has to report a change to
 *   one. Not the comments of its descendants: `Children` is direct too
 */
static JSValue xml_node_comments(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = node_this(ctx, this_val);

    if (!n)
        return JS_EXCEPTION;

    JSValue  out = JS_NewArray(ctx);
    uint32_t i   = 0;

    for (xmlNodePtr c = n->node->children; c; c = c->next) {
        if (c->type != XML_COMMENT_NODE)
            continue;
        JS_SetPropertyUint32(ctx, out, i++,
                             JS_NewString(ctx, c->content
                                               ? (const char *)c->content : ""));
    }
    return out;
}

/* ---------------------------------------------------------------- document */

/* Root */
static JSValue xml_doc_get_root(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlTree *t = JS_GetOpaque(this_val, bta_xml_doc_class_id);

    if (!t)
        return JS_EXCEPTION;

    xmlNodePtr root = t->doc ? xmlDocGetRootElement(t->doc) : t->root;
    if (!root)
        return JS_NULL;
    return xml_node_new(ctx, t, root, false);
}

/* type XmlDocument */
static const JSCFunctionListEntry xml_doc_props[] = {
    /* Root -> XmlNode
     *   the root element of a document, or `null`
     */
    JS_CGETSET_DEF("Root", xml_doc_get_root, NULL),
};

/* ------------------------------------------------------------------- nodes */

/* Name */
static JSValue xml_node_get_name(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = node_this(ctx, this_val);

    return n ? JS_NewString(ctx, (const char *)n->node->name) : JS_EXCEPTION;
}

/* Prefix */
static JSValue xml_node_get_prefix(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = node_this(ctx, this_val);

    if (!n)
        return JS_EXCEPTION;
    return JS_NewString(ctx, n->node->ns && n->node->ns->prefix
                             ? (const char *)n->node->ns->prefix : "");
}

/* Namespace -- the URI, or "" for one in no namespace. */
static JSValue xml_node_get_namespace(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = node_this(ctx, this_val);

    if (!n)
        return JS_EXCEPTION;
    return JS_NewString(ctx, n->node->ns && n->node->ns->href
                             ? (const char *)n->node->ns->href : "");
}

/* Text, which is all the character data under it. */
static JSValue xml_node_get_text(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = node_this(ctx, this_val);

    if (!n)
        return JS_EXCEPTION;

    xmlChar *content = xmlNodeGetContent(n->node);
    if (!content)
        return JS_NewString(ctx, "");

    JSValue out = JS_NewString(ctx, (const char *)content);
    xmlFree(content);
    return out;
}

static JSValue xml_node_set_text(JSContext *ctx, JSValueConst this_val,
                                 JSValueConst val)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;

    size_t      len = 0;
    const char *s   = bta_to_text_len(ctx, &len, val, "Text");
    if (!s)
        return JS_EXCEPTION;
    if (!xml_text_ok(ctx, s, len, "Text")) {
        JS_FreeCString(ctx, s);
        return JS_EXCEPTION;
    }

    /*
     * The children go to the orphan list rather than being freed, because a
     * wrapper somebody is holding has to keep answering. `xmlNodeSetContent`
     * would free them where they stand, which is use-after-free one `Children`
     * read later.
     */
    xmlNodePtr c = n->node->children;
    while (c) {
        xmlNodePtr next = c->next;

        xmlUnlinkNode(c);
        xml_orphan(n->tree, c);
        c = next;
    }
    xmlNodeAddContentLen(n->node, BAD_CAST s, (int)len);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

/*
 * Attr(name) -- the value, "" for one that is there and empty, null for none.
 *
 * **An attribute with no namespace**, which is what a name with no prefix is in
 * XML: `xml:lang` and `lang` are two different attributes, and this answered
 * the first when asked for the second -- `xmlGetProp` matches by local name.
 * `AttrNS(uri, name)` is how the namespaced one is read, and `AttributeNames`
 * still lists the local name of every attribute, so a record mapping a file
 * reports `xml:lang` as unmodelled rather than losing it in silence.
 */
static JSValue xml_node_attr(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "Attr(name) expects the attribute name");

    const char  *name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    xmlChar *v = xmlGetNoNsProp(n->node, BAD_CAST name);
    JS_FreeCString(ctx, name);

    if (!v)
        return JS_NULL;
    JSValue out = JS_NewString(ctx, (const char *)v);
    xmlFree(v);
    return out;
}

/* AttrNS(uri, name) -- the value of an attribute that belongs to a namespace. */
static JSValue xml_node_attr_ns(JSContext *ctx, JSValueConst this_val,
                                int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1]))
        return JS_ThrowTypeError(ctx, "AttrNS(uri, name) expects the namespace "
                                      "URI and the attribute name");

    const char *uri  = JS_ToCString(ctx, argv[0]);
    const char *name = JS_ToCString(ctx, argv[1]);
    if (!uri || !name) {
        if (uri)  JS_FreeCString(ctx, uri);
        if (name) JS_FreeCString(ctx, name);
        return JS_EXCEPTION;
    }
    if (!xml_name_ok(name)) {
        JSValue e = JS_ThrowTypeError(ctx, "AttrNS: '%s' is not an XML "
                                           "attribute name", name);
        JS_FreeCString(ctx, uri);
        JS_FreeCString(ctx, name);
        return e;
    }

    xmlChar *v = xmlGetNsProp(n->node, BAD_CAST name, BAD_CAST uri);
    JS_FreeCString(ctx, uri);
    JS_FreeCString(ctx, name);

    if (!v)
        return JS_NULL;
    JSValue out = JS_NewString(ctx, (const char *)v);
    xmlFree(v);
    return out;
}

/* SetAttr(name, value) */
static JSValue xml_node_set_attr(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1]))
        return JS_ThrowTypeError(ctx, "SetAttr(name, value) expects the name "
                                      "and the value as text");

    size_t      vlen = 0;
    const char *name = JS_ToCString(ctx, argv[0]);
    const char *v    = JS_ToCStringLen(ctx, &vlen, argv[1]);
    if (!name || !v) {
        if (name) JS_FreeCString(ctx, name);
        if (v)    JS_FreeCString(ctx, v);
        return JS_EXCEPTION;
    }
    if (!xml_name_ok(name)) {
        JSValue e = JS_ThrowTypeError(ctx, "SetAttr: '%s' is not an XML "
                                           "attribute name", name);
        JS_FreeCString(ctx, name);
        JS_FreeCString(ctx, v);
        return e;
    }
    if (!xml_text_ok(ctx, v, vlen, "SetAttr")) {
        JS_FreeCString(ctx, name);
        JS_FreeCString(ctx, v);
        return JS_EXCEPTION;
    }

    /* Written as an attribute it is a declaration to whoever reads the text and
     * nothing to this tree -- and a second one beside a real declaration, which is
     * a document no parser takes. */
    if (!strcmp(name, "xmlns")) {
        JS_FreeCString(ctx, name);
        JS_FreeCString(ctx, v);
        return JS_ThrowTypeError(ctx, "SetAttr: 'xmlns' declares a namespace and is "
                                      "not an attribute -- SetNamespace(uri) is the "
                                      "verb for it");
    }

    xmlAttrPtr made = xmlSetProp(n->node, BAD_CAST name, BAD_CAST v);
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, v);
    if (!made)
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

/*
 * SetAttrNS(uri, name, value) -- writes an attribute that belongs to a
 * namespace, which is how `xml:lang` is spelled.
 *
 * **The namespace has to be in scope, and it is looked up rather than made
 * here.**  A declaration belongs to the document; inventing one would put a
 * prefix on an element that never asked for it, and an attribute namespace
 * cannot be a default one -- a default declaration does not apply to
 * attributes, so the value would come back namespace-less.  The XML namespace
 * (`xml:lang`, `xml:space`) is built into every document, so it is always
 * found, on a detached element too -- measured against libxml2 2.12.
 */
static JSValue xml_node_set_attr_ns(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 3 || !JS_IsString(argv[0]) || !JS_IsString(argv[1]) ||
        !JS_IsString(argv[2]))
        return JS_ThrowTypeError(ctx, "SetAttrNS(uri, name, value) expects the "
                                      "namespace, the name and the value as text");

    size_t      ulen = 0, vlen = 0;
    const char *uri  = JS_ToCStringLen(ctx, &ulen, argv[0]);
    const char *name = JS_ToCString(ctx, argv[1]);
    const char *v    = JS_ToCStringLen(ctx, &vlen, argv[2]);
    if (!uri || !name || !v) {
        if (uri)  JS_FreeCString(ctx, uri);
        if (name) JS_FreeCString(ctx, name);
        if (v)    JS_FreeCString(ctx, v);
        return JS_EXCEPTION;
    }
    if (!xml_name_ok(name)) {
        JSValue e = JS_ThrowTypeError(ctx, "SetAttrNS: '%s' is not an XML "
                                           "attribute name", name);
        JS_FreeCString(ctx, uri);
        JS_FreeCString(ctx, name);
        JS_FreeCString(ctx, v);
        return e;
    }

    if (!xml_text_ok(ctx, uri, ulen, "SetAttrNS") ||
        !xml_text_ok(ctx, v, vlen, "SetAttrNS")) {
        JS_FreeCString(ctx, uri);
        JS_FreeCString(ctx, name);
        JS_FreeCString(ctx, v);
        return JS_EXCEPTION;
    }

    /* Not `xmlSearchNsByHref` for the rest: asked about an element it answers a
     * *default* declaration, which an attribute cannot use -- the attribute was
     * written bare and read back in no namespace. The element's own spelling is
     * the answer for one that was removed and declares nothing. */
    xmlNsPtr ns;

    if (!strcmp(uri, (const char *)XML_XML_NAMESPACE)) {
        ns = xmlSearchNsByHref(n->node->doc, n->node, BAD_CAST uri);
    } else {
        ns = xml_ns_prefixed(n->node, uri);
        if (!ns && n->node->ns && n->node->ns->prefix && n->node->ns->href &&
            !strcmp((const char *)n->node->ns->href, uri))
            ns = n->node->ns;
    }
    if (!ns) {
        JSValue e = JS_ThrowTypeError(ctx,
            "SetAttrNS: no prefix for '%s' is declared on this element or around "
            "it -- declare one with DeclareNamespace(uri, prefix), on this element "
            "or an ancestor", uri);
        JS_FreeCString(ctx, uri);
        JS_FreeCString(ctx, name);
        JS_FreeCString(ctx, v);
        return e;
    }

    xmlAttrPtr made = xmlSetNsProp(n->node, ns, BAD_CAST name, BAD_CAST v);
    JS_FreeCString(ctx, uri);
    JS_FreeCString(ctx, name);
    JS_FreeCString(ctx, v);
    if (!made)
        return JS_ThrowPlainError(ctx, "SetAttrNS: libxml2 could not set "
                                       "the attribute");
    return JS_UNDEFINED;
}

/* RemoveAttrNS(uri, name) */
static JSValue xml_node_remove_attr_ns(JSContext *ctx, JSValueConst this_val,
                                       int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1]))
        return JS_ThrowTypeError(ctx, "RemoveAttrNS(uri, name) expects the "
                                      "namespace URI and the attribute name");

    const char *uri  = JS_ToCString(ctx, argv[0]);
    const char *name = JS_ToCString(ctx, argv[1]);
    if (!uri || !name) {
        if (uri)  JS_FreeCString(ctx, uri);
        if (name) JS_FreeCString(ctx, name);
        return JS_EXCEPTION;
    }

    /*
     * `xmlHasNsProp` also answers a default the DTD declares, and what it hands
     * back then is the DTD's `xmlAttribute` declaration cast to an attribute:
     * `xmlRemoveProp` walks its "parent" (the DTD) as if it were an element and
     * the process dies.  Only an attribute the element really carries can be
     * removed; a default is not in the element to take out.
     */
    xmlAttrPtr a = xmlHasNsProp(n->node, BAD_CAST name, BAD_CAST uri);
    if (a && a->type == XML_ATTRIBUTE_NODE)
        xmlRemoveProp(a);

    JS_FreeCString(ctx, uri);
    JS_FreeCString(ctx, name);
    return JS_UNDEFINED;
}

/* RemoveAttr(name) */
static JSValue xml_node_remove_attr(JSContext *ctx, JSValueConst this_val,
                                    int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "RemoveAttr(name) expects the attribute "
                                      "name");

    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;
    xmlUnsetProp(n->node, BAD_CAST name);
    JS_FreeCString(ctx, name);
    return JS_UNDEFINED;
}

/*
 * AttributeNames()
 *
 * Local names, because that is what `Attr` and `SetAttr` take. An `xmlns`
 * declaration is not an attribute in libxml2's tree and is not in this list --
 * it is the namespace, which `Namespace` and `SetNamespace` are for.
 */
static JSValue xml_node_attribute_names(JSContext *ctx, JSValueConst this_val,
                                        int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;

    JSValue out = JS_NewArray(ctx);
    uint32_t i  = 0;

    for (xmlAttrPtr a = n->node->properties; a; a = a->next) {
        JSValue name = JS_NewString(ctx, (const char *)a->name);

        if (JS_IsException(name)) {
            JS_FreeValue(ctx, out);
            return JS_EXCEPTION;
        }
        JS_SetPropertyUint32(ctx, out, i++, name);
    }
    return out;
}

/* Children -- the element children, which is what a record mapper walks. */
static JSValue xml_node_children(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;

    JSValue  out = JS_NewArray(ctx);
    uint32_t i   = 0;

    for (xmlNodePtr c = n->node->children; c; c = c->next) {
        if (c->type != XML_ELEMENT_NODE)
            continue;
        JSValue w = xml_node_new(ctx, n->tree, c, false);

        if (JS_IsException(w)) {
            JS_FreeValue(ctx, out);
            return JS_EXCEPTION;
        }
        JS_SetPropertyUint32(ctx, out, i++, w);
    }
    return out;
}

static bool xml_named(xmlNodePtr node, const char *name)
{
    return node->type == XML_ELEMENT_NODE &&
           strcmp((const char *)node->name, name) == 0;
}

/* Find(name) -- the first direct child element called that, or null. */
static JSValue xml_node_find(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "Find(name) expects an element name");

    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;

    for (xmlNodePtr c = n->node->children; c; c = c->next) {
        if (!xml_named(c, name))
            continue;
        JS_FreeCString(ctx, name);
        return xml_node_new(ctx, n->tree, c, false);
    }
    JS_FreeCString(ctx, name);
    return JS_NULL;
}

/* FindAll(name) -- every direct child element called that. */
static JSValue xml_node_find_all(JSContext *ctx, JSValueConst this_val,
                                 int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "FindAll(name) expects an element name");

    const char *name = JS_ToCString(ctx, argv[0]);
    if (!name)
        return JS_EXCEPTION;

    JSValue  out = JS_NewArray(ctx);
    uint32_t i   = 0;

    for (xmlNodePtr c = n->node->children; c; c = c->next) {
        if (!xml_named(c, name))
            continue;
        JSValue w = xml_node_new(ctx, n->tree, c, false);

        if (JS_IsException(w)) {
            JS_FreeCString(ctx, name);
            JS_FreeValue(ctx, out);
            return JS_EXCEPTION;
        }
        JS_SetPropertyUint32(ctx, out, i++, w);
    }
    JS_FreeCString(ctx, name);
    return out;
}

/* Add(child) -- a node or an element name. */
static JSValue xml_node_add(JSContext *ctx, JSValueConst this_val,
                            int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Add(child) expects a node or an "
                                      "element name");
    /*
     * **A surplus argument is refused, and it used to be silent.** `Add(name,
     * text)` wrote an element and dropped the value -- the call a programmer
     * writes first, and the one every other DOM answers by putting the text
     * in. `Add` answers the node; the value goes on what it answers.
     */
    if (argc > 1)
        return JS_ThrowTypeError(ctx, "Add(child) takes one argument -- the "
                                      "node or the element name. The value goes "
                                      "on what it answers: "
                                      "parent.Add(Xml.Element(\"Name\")).Text = "
                                      "text");
    return xml_place_child(ctx, n, -1, argv[0]);
}

/* Insert(index, child) */
static JSValue xml_node_insert(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 2)
        return JS_ThrowTypeError(ctx, "Insert(index, child) expects the "
                                      "position and the node");

    int32_t index = 0;
    if (!bta_to_int(ctx, argv[0], "Insert", &index))
        return JS_EXCEPTION;
    if (index < 0)
        return JS_ThrowRangeError(ctx, "Insert: %d is not a position", index);
    return xml_place_child(ctx, n, index, argv[1]);
}

/* Remove() -- out of the tree, and the wrapper stops answering. */
static JSValue xml_node_remove(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;

    /*
     * **An argument is refused, and the silence was total.** `Remove()`
     * declares no parameters, so `parent.Remove(child)` -- the call a DOM
     * reads as *take this child out* -- took the **parent** out instead: on a
     * document's root the body was gone and `Root` was `null`, and
     * `File.SaveXml` wrote a two-line file where the plan was. The wrapper
     * half was already caught (`child.Remove()` on a removed node throws);
     * this is the call that named the wrong node.
     */
    if (argc > 0)
        return JS_ThrowTypeError(ctx, "Remove() takes no arguments and takes "
                                      "*this* node out -- call it on the node "
                                      "to remove: child.Remove()");

    xmlUnlinkNode(n->node);

    /* A detached tree whose root is the node being removed has no root any
     * more, and saying so is what keeps it from being freed twice -- once from
     * the orphan list and once as the root. */
    if (n->tree->root == n->node)
        n->tree->root = NULL;
    xml_orphan(n->tree, n->node);
    n->node = NULL;
    return JS_UNDEFINED;
}

/* Parent -- null for a root, and for a node whose parent is not an element. */
static JSValue xml_node_get_parent(JSContext *ctx, JSValueConst this_val)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;

    xmlNodePtr p = n->node->parent;
    if (!p || p->type != XML_ELEMENT_NODE)
        return JS_NULL;
    return xml_node_new(ctx, n->tree, p, false);
}

/* Copy() -- a detached subtree of its own. */
static JSValue xml_node_copy(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;

    xmlNodePtr copy = xml_copy_out(n->tree, n->node, NULL);
    if (!copy)
        return JS_EXCEPTION;
    return xml_node_new(ctx, xml_tree_root(copy), copy, true);
}

/* SetNamespace(uri, [prefix]) */
static JSValue xml_node_set_namespace(JSContext *ctx, JSValueConst this_val,
                                      int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 1 || !JS_IsString(argv[0]))
        return JS_ThrowTypeError(ctx, "SetNamespace(uri, [prefix]) expects "
                                      "the URI");
    if (argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1]) &&
        !JS_IsString(argv[1]))
        return JS_ThrowTypeError(ctx, "SetNamespace(uri, [prefix]) expects "
                                      "the prefix as text");

    size_t      ulen   = 0;
    const char *uri    = JS_ToCStringLen(ctx, &ulen, argv[0]);
    bool        given  = argc > 1 && JS_IsString(argv[1]);
    const char *prefix = given ? JS_ToCString(ctx, argv[1]) : NULL;

    if (!uri || (given && !prefix)) {
        if (uri)    JS_FreeCString(ctx, uri);
        if (prefix) JS_FreeCString(ctx, prefix);
        return JS_EXCEPTION;
    }
    if (!xml_text_ok(ctx, uri, ulen, "SetNamespace") ||
        (prefix && !xml_prefix_ok(ctx, uri, prefix, "SetNamespace"))) {
        JS_FreeCString(ctx, uri);
        if (prefix) JS_FreeCString(ctx, prefix);
        return JS_EXCEPTION;
    }

    /*
     * The element's own declarations first, because `xmlNewNs` refuses a
     * prefix the element already declares -- answering NULL with nothing said.
     * The same URI again is the declaration there is; another URI for a prefix
     * already declared here is refused in words, since rewriting it would move
     * every descendant that uses it along with this element.
     */
    xmlNsPtr ns = NULL;
    for (xmlNsPtr d = n->node->nsDef; d; d = d->next) {
        bool same = prefix ? d->prefix && !strcmp((const char *)d->prefix, prefix)
                           : !d->prefix;
        if (!same)
            continue;
        if (!d->href || strcmp((const char *)d->href, uri)) {
            JSValue e = JS_ThrowTypeError(ctx, "SetNamespace: <%s> already "
                                          "declares %s%s%s as '%s'",
                                          (const char *)n->node->name,
                                          prefix ? "the prefix '" : "the default "
                                                                    "namespace",
                                          prefix ? prefix : "",
                                          prefix ? "'" : "",
                                          d->href ? (const char *)d->href : "");
            JS_FreeCString(ctx, uri);
            if (prefix)
                JS_FreeCString(ctx, prefix);
            return e;
        }
        ns = d;
        break;
    }

    /* Then the one in reach, or it would be written twice -- in a detached tree
     * too, which the search used to skip for want of a document and so declared
     * the parent's namespace again on every child (`xml_ns_in_scope`). */
    if (!ns && n->node->parent) {
        ns = xml_ns_in_scope(n->node->parent, prefix);
        if (ns && (!ns->href || strcmp((const char *)ns->href, uri)))
            ns = NULL;
    }
    if (!ns)
        ns = xmlNewNs(n->node, BAD_CAST uri, prefix ? BAD_CAST prefix : NULL);

    JS_FreeCString(ctx, uri);
    if (prefix)
        JS_FreeCString(ctx, prefix);
    if (!ns)
        return JS_ThrowTypeError(ctx, "SetNamespace: libxml2 refused the "
                                      "declaration");

    /* The declaration is over the children too, and they keep what they had. */
    xmlSetNs(n->node, ns);
    xml_settle_ns(n->node);
    return JS_UNDEFINED;
}

/*
 * DeclareNamespace(uri, prefix) -- binds a prefix on this element, for its
 * attributes and its descendants, **without putting the element in it.**
 *
 * `SetAttrNS` looks a namespace up in scope and has always done so, which is what
 * every format with prefixed attributes needs: OOXML writes `xmlns:r="…"` on the
 * workbook and `r:id` on each sheet. What was missing was a way to *declare* `r`
 * -- `SetNamespace(uri, "r")` moves the element into the namespace, and the only
 * spelling that worked was moving it there and back, which left a declaration on
 * every sheet. A prefix is required: a default namespace declared on an element
 * applies to that element itself, so "declare it without moving the element" is a
 * contradiction there, and `SetNamespace` is the verb for it.
 *
 * A prefix already bound to the same URI in scope is the declaration there is and
 * nothing is written. One bound to a **different** URI here or above is refused:
 * shadowing a prefix is legal XML, and it is also how a document comes to mean
 * something else once it is written, since whatever below already used the prefix
 * would move with it.
 */
static JSValue xml_node_declare_namespace(JSContext *ctx, JSValueConst this_val,
                                          int argc, JSValueConst *argv)
{
    BtaXmlNode *n = node_this(ctx, this_val);
    if (!n)
        return JS_EXCEPTION;
    if (argc < 2 || !JS_IsString(argv[0]) || !JS_IsString(argv[1]))
        return JS_ThrowTypeError(ctx, "DeclareNamespace(uri, prefix) expects the URI "
                                      "and the prefix as text");

    size_t      ulen   = 0;
    const char *uri    = JS_ToCStringLen(ctx, &ulen, argv[0]);
    const char *prefix = JS_ToCString(ctx, argv[1]);
    JSValue     r      = JS_UNDEFINED;

    if (!uri || !prefix) {
        if (uri)    JS_FreeCString(ctx, uri);
        if (prefix) JS_FreeCString(ctx, prefix);
        return JS_EXCEPTION;
    }

    if (!xml_text_ok(ctx, uri, ulen, "DeclareNamespace")) {
        r = JS_EXCEPTION;
    } else if (!xml_prefix_ok(ctx, uri, prefix, "DeclareNamespace")) {
        r = JS_EXCEPTION;
    } else {
        xmlNsPtr there = xml_ns_in_scope(n->node, prefix);

        if (there && there->href && !strcmp((const char *)there->href, uri)) {
            /* already in scope: nothing to write */
        } else if (there) {
            r = JS_ThrowTypeError(ctx, "DeclareNamespace: the prefix '%s' is already "
                                       "bound to '%s' here or above, and binding it "
                                       "again would change what the elements using it "
                                       "mean", prefix,
                                  there->href ? (const char *)there->href : "");
        } else if (!xmlNewNs(n->node, BAD_CAST uri, BAD_CAST prefix)) {
            r = JS_ThrowPlainError(ctx, "DeclareNamespace: libxml2 refused the "
                                        "declaration");
        } else {
            /* A removed node may be using the prefix with nobody declaring it. */
            xml_settle_ns(n->node);
        }
    }
    JS_FreeCString(ctx, uri);
    JS_FreeCString(ctx, prefix);
    return r;
}

/* type XmlNode */
static const JSCFunctionListEntry xml_node_props[] = {
    /* Name -> string
     *   the local name, the prefix, the URI — `""` when there is none
     */
    JS_CGETSET_DEF("Name",      xml_node_get_name,      NULL),
    /* Prefix -> string
     *   the prefix, `""` when there is none
     */
    JS_CGETSET_DEF("Prefix",    xml_node_get_prefix,    NULL),
    /* Namespace -> string
     *   the URI, `""` when there is none
     */
    JS_CGETSET_DEF("Namespace", xml_node_get_namespace, NULL),
    /* Text -> string
     *   all the character data under an element; assigning replaces the
     *   children. **Text XML cannot carry is refused**, naming the character: a
     *   NUL, a control character other than tab, newline and return, U+FFFE/FFFF
     *   or half a surrogate pair -- written, each was a document `Xml.Parse` could
     *   not read back, and a NUL cut the text short in silence
     */
    JS_CGETSET_DEF("Text",      xml_node_get_text,      xml_node_set_text),
    /* Parent -> XmlNode
     *   the parent element, or `null` for a root or a detached node
     */
    JS_CGETSET_DEF("Parent",    xml_node_get_parent,    NULL),
    /* Children -> XmlNode[]
     *   its element children, in order
     */
    JS_CGETSET_DEF("Children",  xml_node_children,      NULL),
    /* IsEmpty -> boolean
     *   whether the element has nothing inside at all: no element, no text, no
     *   comment, no processing instruction. Attributes do not count. **The one
     *   question `Children` and `Text` cannot answer together** -- an element
     *   holding only a comment reads as both empty on them
     */
    JS_CGETSET_DEF("IsEmpty",   xml_node_get_empty,     NULL),
    /* Comments -> string[]
     *   the text of the comments directly under this element, in order -- what
     *   `Text` cannot carry, so a change to one can be reported
     */
    JS_CGETSET_DEF("Comments",  xml_node_comments,      NULL),
    /* Attr(name) -> string
     *   the value of an attribute **with no namespace**, `""` for one that is
     *   present and empty, `null` for one that is not
     */
    JS_CFUNC_DEF("Attr",           1, xml_node_attr),
    /* SetAttr(name, value)
     *   both as text; creates or replaces. A value XML cannot carry is refused, as
     *   `Text` refuses one, and so is `xmlns`, which is a declaration:
     *   `SetNamespace` writes it
     */
    JS_CFUNC_DEF("SetAttr",        2, xml_node_set_attr),
    /* RemoveAttr(name)
     *   takes the attribute with no namespace away; one that is not there is
     *   not an error
     */
    JS_CFUNC_DEF("RemoveAttr",     1, xml_node_remove_attr),
    /* AttrNS(uri, name) -> string
     *   the same for an attribute in a namespace — `xml:lang` is
     *   `AttrNS("http://www.w3.org/XML/1998/namespace", "lang")`, since an
     *   unprefixed name means no namespace at all. `SetAttrNS` refuses a
     *   namespace not declared in scope
     */
    JS_CFUNC_DEF("AttrNS",         2, xml_node_attr_ns),
    /* SetAttrNS(uri, name, value)
     *   writes one. The namespace has to have a prefix in scope -- declared on this
     *   element or an ancestor, by `DeclareNamespace` or by a parsed document. A
     *   default declaration is not one: it does not apply to attributes
     */
    JS_CFUNC_DEF("SetAttrNS",      3, xml_node_set_attr_ns),
    /* RemoveAttrNS(uri, name)
     *   takes away the attribute in that namespace; one that is not there --
     *   or only a DTD's default -- is not an error
     */
    JS_CFUNC_DEF("RemoveAttrNS",   2, xml_node_remove_attr_ns),
    /* AttributeNames() -> string[]
     *   the local names, sorted as the file had them
     */
    JS_CFUNC_DEF("AttributeNames", 0, xml_node_attribute_names),
    /* Find(name) -> XmlNode
     *   the first direct child element with that local name, or `null`
     */
    JS_CFUNC_DEF("Find",           1, xml_node_find),
    /* FindAll(name) -> XmlNode[]
     *   every direct child element with it
     */
    JS_CFUNC_DEF("FindAll",        1, xml_node_find_all),
    /* Add(child) -> XmlNode
     *   a node or an element name. An element with no namespace added under a
     *   default namespace **takes it** -- and so does what is under it with none --
     *   because that is what the written text says; the tree used to answer `""`
     *   for it while the text, read back, answered the URI. A second argument
     *   is refused: the value goes on what it answers --
     *   `parent.Add(Xml.Element("Name")).Text = text`. What has a namespace keeps
     *   it wherever it is put, attributes too: a declaration is written where the
     *   new place has none that says the same
     */
    JS_CFUNC_DEF("Add",            1, xml_node_add),
    /* Insert(index, child) -> XmlNode
     *   before the element child at `index`, or at the end
     */
    JS_CFUNC_DEF("Insert",         2, xml_node_insert),
    /* Remove()
     *   takes the node out for good. **An argument is refused** -- it is
     *   *this* node that goes, so `child.Remove()` and not
     *   `parent.Remove(child)`, which took the parent out
     */
    JS_CFUNC_DEF("Remove",         0, xml_node_remove),
    /* Copy() -> XmlNode
     *   a detached subtree of its own
     */
    JS_CFUNC_DEF("Copy",           0, xml_node_copy),
    /* SetNamespace(uri, [prefix])
     *   puts the element in that namespace, reusing a declaration already in
     *   reach -- in a detached tree too, where it used to declare it again. What
     *   is under it keeps the namespace it had, and what had none takes a default
     *   one, as with `Add`
     */
    JS_CFUNC_DEF("SetNamespace",   2, xml_node_set_namespace),
    /* DeclareNamespace(uri, prefix)
     *   binds `prefix` to `uri` on this element, for its attributes and what is
     *   under it, **without putting the element in that namespace** -- what
     *   `SetAttrNS` then finds, as OOXML's `xmlns:r` on a workbook and `r:id` on
     *   each sheet. A prefix is required (a default namespace is `SetNamespace`'s);
     *   one already bound to the same URI in scope writes nothing, and one bound to
     *   another URI here or above is refused
     */
    JS_CFUNC_DEF("DeclareNamespace", 2, xml_node_declare_namespace),
};

/* ------------------------------------------------------------------ schema */

/*
 * A compiled XSD, and the one thing it is for: **rejecting a document before
 * anything reads it.**
 *
 * An application that opens somebody else's file checks it here first, and the
 * check is cheap to repeat once the schema is compiled: measured on libxml2
 * 2.12.10 with the 240 KB MSPDI schema, compiling is 70-90 ms and validating
 * is ~2.9 us a task (3 ms for a thousand, 23 ms for eight thousand). So the
 * compile is the object and the validation is the verb -- `Xml.Schema(text)`
 * once, `Validate` as often as a file arrives.
 *
 * ## What it deliberately does not do
 *
 * **Nothing is written into the document.** libxml2's validator can add a
 * schema's default and fixed attributes to the instance when it is asked with
 * `XML_SCHEMA_VAL_VC_I_CREATE` -- measured, two attributes appear in the tree
 * -- and this never sets it. `SaveXml`'s whole promise is that it touches only
 * what the shape models, and a validation that quietly added a default would
 * write it to the file.
 *
 * **A schema has to be self-contained.** `xs:include`, `xs:redefine` and an
 * `xs:import` carrying a `schemaLocation` are refused before the compiler sees
 * them, because libxml2 resolves those through the process's external entity
 * loader -- a local file or an URL -- and a failed *remote* import is only a
 * warning: the schema compiles anyway and validates against something
 * incomplete, in silence. The official MSPDI schema is one file with no
 * includes, which is the shape this asks for.
 *
 * **A detached element is not a schema.** The compiler needs a document to
 * resolve names against, so `Xml.Element` built by hand is refused and a
 * document (`Xml.Parse`, `File.LoadXml`) or text is the road.
 */
typedef struct {
    xmlSchemaPtr schema;
} BtaXmlSchema;

static void xml_schema_finalizer(JSRuntime *rt, JSValue val)
{
    BtaXmlSchema *s = JS_GetOpaque(val, bta_xml_schema_class_id);

    if (!s)
        return;
    if (s->schema)
        xmlSchemaFree(s->schema);
    js_free_rt(rt, s);
}

static const JSClassDef xml_schema_class = {
    "XmlSchema",
    .finalizer = xml_schema_finalizer,
};

/* One validation error as libxml2 reports it: a line, a column it usually has
 * none of, and a sentence naming the element and what it expected. */
typedef struct {
    int   line;
    int   column;
    char *message;
} BtaXmlProblem;

static void xml_problem_free(gpointer p)
{
    BtaXmlProblem *problem = p;

    if (problem) {
        g_free(problem->message);
        g_free(problem);
    }
}

/*
 * **`xmlStructuredErrorFunc` gained its `const` in libxml2 2.12, and the
 * suite's Clang job runs on Ubuntu 24.04, whose 2.9.14 spells the parameter
 * `xmlErrorPtr`.** Passing the callback below there is an incompatible
 * function pointer type at the assignment, which Clang refuses by default --
 * while GCC 13 only warns, which is why the failure came from `tests/asan.sh`
 * (the one job built with Clang) and not from the ordinary one. The const is
 * the whole of the difference: same pointer, same fields, so the parameter
 * follows the header and the body reads the same either way. A new
 * libxml2 callback in this file wants the typedef the header has, not this
 * file's opinion about const.
 */
#if LIBXML_VERSION >= 21200
static void xml_collect_problem(void *data, const xmlError *e)
#else
static void xml_collect_problem(void *data, xmlErrorPtr e)
#endif
{
    GPtrArray *problems = data;

    if (!problems || !e || e->level == XML_ERR_WARNING)
        return;

    BtaXmlProblem *p   = g_new0(BtaXmlProblem, 1);
    char          *msg = g_strdup(e->message ? e->message
                                             : "the XML is not valid");

    g_strchomp(msg);
    p->line    = e->line;
    p->column  = e->int2;
    p->message = msg;
    g_ptr_array_add(problems, p);
}

static const char *XML_XSD_NS = "http://www.w3.org/2001/XMLSchema";

/*
 * The document a schema is compiled from. A string is parsed with this file's
 * own flags, so a schema is held to the same security negatives a document is
 * (`XML_PARSE_NONET`, no entities, no DTD); a parsed document, or a node in
 * one, is the caller's and borrowed.
 */
static xmlDocPtr xml_schema_doc(JSContext *ctx, JSValueConst source, bool *ours)
{
    *ours = false;

    if (JS_IsString(source)) {
        size_t      len = 0;
        const char *s   = JS_ToCStringLen(ctx, &len, source);

        if (!s)
            return NULL;
        if (len > (size_t)INT_MAX) {
            JS_FreeCString(ctx, s);
            JS_ThrowRangeError(ctx, "Xml.Schema: %zu bytes is more than XML "
                                    "can be read in one piece", len);
            return NULL;
        }
        xmlResetLastError();
        xmlDocPtr doc = xmlReadMemory(s, (int)len, NULL, NULL, XML_FLAGS);

        JS_FreeCString(ctx, s);
        if (!doc) {
            xml_throw_last(ctx);
            return NULL;
        }
        *ours = true;
        return doc;
    }

    BtaXmlTree *t = JS_GetOpaque(source, bta_xml_doc_class_id);
    if (t && t->doc)
        return t->doc;

    BtaXmlNode *n = JS_GetOpaque(source, bta_xml_node_class_id);
    if (n && n->node && n->tree->doc)
        return n->tree->doc;
    if (n && n->node) {
        JS_ThrowTypeError(ctx, "Xml.Schema: a detached element has no document "
                               "to compile a schema from -- pass its text or a "
                               "parsed document");
        return NULL;
    }

    JS_ThrowTypeError(ctx, "Xml.Schema(source) expects the schema as text, a "
                           "document or an element");
    return NULL;
}

static bool xml_schema_root_ok(JSContext *ctx, xmlDocPtr doc)
{
    xmlNodePtr root = xmlDocGetRootElement(doc);

    if (!root) {
        JS_ThrowTypeError(ctx, "Xml.Schema: the document has no root element");
        return false;
    }

    const char *ns = root->ns && root->ns->href
                   ? (const char *)root->ns->href : "";

    if (strcmp((const char *)root->name, "schema") || strcmp(ns, XML_XSD_NS)) {
        JS_ThrowTypeError(ctx, "Xml.Schema: expected an XML Schema (<xs:schema> "
                               "in %s), got <%s> in '%s'",
                           XML_XSD_NS, (const char *)root->name, ns);
        return false;
    }
    return true;
}

/* The declaration that would make the compiler load another document, or NULL.
 * An `xs:import` with no `schemaLocation` locates nothing and is left alone. */
static xmlNodePtr xml_schema_loads(xmlNodePtr node)
{
    for (; node; node = node->next) {
        if (node->type != XML_ELEMENT_NODE)
            continue;

        bool xsd = node->ns && node->ns->href &&
                   !strcmp((const char *)node->ns->href, XML_XSD_NS);

        if (xsd) {
            const char *name = (const char *)node->name;
            bool        does = !strcmp(name, "include") ||
                               !strcmp(name, "redefine") ||
                               (!strcmp(name, "import") &&
                                xmlHasProp(node, BAD_CAST "schemaLocation"));
            if (does)
                return node;
        }

        xmlNodePtr inner = xml_schema_loads(node->children);

        if (inner)
            return inner;
    }
    return NULL;
}

/* Schema(source) */
static JSValue xml_schema(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Xml.Schema(source) expects the schema as "
                                      "text, a document or an element");

    bool      ours = false;
    xmlDocPtr doc  = xml_schema_doc(ctx, argv[0], &ours);

    if (!doc)
        return JS_EXCEPTION;
    if (!xml_schema_root_ok(ctx, doc)) {
        if (ours)
            xmlFreeDoc(doc);
        return JS_EXCEPTION;
    }

    xmlNodePtr loads = xml_schema_loads(xmlDocGetRootElement(doc));

    if (loads) {
        JSValue e = JS_ThrowTypeError(ctx, "Xml.Schema: <%s> would make the "
                                           "compiler load another document, and "
                                           "this refuses to fetch one -- a schema "
                                           "has to be self-contained, so resolve "
                                           "it into one document first",
                                      (const char *)loads->name);
        if (ours)
            xmlFreeDoc(doc);
        return e;
    }

    GPtrArray *problems = g_ptr_array_new_with_free_func(xml_problem_free);
    xmlSchemaParserCtxtPtr pctxt = xmlSchemaNewDocParserCtxt(doc);

    if (!pctxt) {
        g_ptr_array_free(problems, TRUE);
        if (ours)
            xmlFreeDoc(doc);
        return JS_ThrowPlainError(ctx, "Xml.Schema: libxml2 could not make a "
                                       "schema parser");
    }
    xmlSchemaSetParserStructuredErrors(pctxt, xml_collect_problem, problems);
    xmlSchemaPtr schema = xmlSchemaParse(pctxt);

    xmlSchemaFreeParserCtxt(pctxt);
    if (ours)
        xmlFreeDoc(doc);

    if (!schema) {
        const char *why = problems->len
                        ? ((BtaXmlProblem *)g_ptr_array_index(problems, 0))->message
                        : "the schema could not be compiled";
        JSValue e = JS_ThrowSyntaxError(ctx, "Xml.Schema: %s", why);

        g_ptr_array_free(problems, TRUE);
        return e;
    }
    g_ptr_array_free(problems, TRUE);

    JSValue proto = JS_GetClassProto(ctx, bta_xml_schema_class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, bta_xml_schema_class_id);

    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        xmlSchemaFree(schema);
        return obj;
    }

    BtaXmlSchema *s = js_mallocz(ctx, sizeof *s);

    if (!s) {
        JS_FreeValue(ctx, obj);
        xmlSchemaFree(schema);
        return JS_EXCEPTION;
    }
    s->schema = schema;
    JS_SetOpaque(obj, s);
    return obj;
}

/* Validate(source) */
static JSValue xml_schema_validate(JSContext *ctx, JSValueConst this_val,
                                   int argc, JSValueConst *argv)
{
    BtaXmlSchema *s = JS_GetOpaque(this_val, bta_xml_schema_class_id);

    if (!s || !s->schema)
        return JS_ThrowTypeError(ctx, "Validate: this is not an XML Schema");
    if (argc < 1)
        return JS_ThrowTypeError(ctx, "Validate(source) expects a document or "
                                      "an element");

    xmlDocPtr   doc  = NULL;
    xmlNodePtr  node = NULL;
    BtaXmlTree *t    = JS_GetOpaque(argv[0], bta_xml_doc_class_id);

    if (t) {
        doc = t->doc;
    } else {
        BtaXmlNode *n = JS_GetOpaque(argv[0], bta_xml_node_class_id);

        if (!n || !n->node)
            return JS_ThrowTypeError(ctx, "Validate(source) expects a document "
                                          "or an element");
        if (!n->tree->doc)
            return JS_ThrowTypeError(ctx, "Validate: a detached element is in "
                                          "no document, and the validator needs "
                                          "one -- validate a parsed document or "
                                          "one of its elements");
        doc  = n->tree->doc;
        node = n->node;
    }

    if (!doc || !xmlDocGetRootElement(doc))
        return JS_ThrowTypeError(ctx, "Validate: the document has no root "
                                      "element");

    GPtrArray *problems = g_ptr_array_new_with_free_func(xml_problem_free);
    xmlSchemaValidCtxtPtr vctxt = xmlSchemaNewValidCtxt(s->schema);

    if (!vctxt) {
        g_ptr_array_free(problems, TRUE);
        return JS_ThrowPlainError(ctx, "Validate: libxml2 could not make a "
                                       "validator");
    }
    xmlSchemaSetValidStructuredErrors(vctxt, xml_collect_problem, problems);

    int rc = node ? xmlSchemaValidateOneElement(vctxt, node)
                  : xmlSchemaValidateDoc(vctxt, doc);

    xmlSchemaFreeValidCtxt(vctxt);

    if (rc < 0) {
        const char *why = problems->len
                        ? ((BtaXmlProblem *)g_ptr_array_index(problems, 0))->message
                        : "the schema validator could not run";
        JSValue e = JS_ThrowPlainError(ctx, "Validate: %s", why);

        g_ptr_array_free(problems, TRUE);
        return e;
    }

    JSValue out = JS_NewArray(ctx);

    for (guint i = 0; i < problems->len; i++) {
        BtaXmlProblem *p = g_ptr_array_index(problems, i);
        JSValue        o = JS_NewObject(ctx);

        JS_SetPropertyStr(ctx, o, "Message", JS_NewString(ctx, p->message));
        JS_SetPropertyStr(ctx, o, "Line",    JS_NewInt32(ctx, p->line));
        JS_SetPropertyStr(ctx, o, "Column",  JS_NewInt32(ctx, p->column));
        JS_SetPropertyUint32(ctx, out, i, o);
    }
    g_ptr_array_free(problems, TRUE);
    return out;
}

/* type XmlSchema */
static const JSCFunctionListEntry xml_schema_props[] = {
    /* Validate(source) -> { Message, Line, Column }[]
     *   checks a document, or an element in one, against this schema. An empty
     *   array means valid; each problem carries the line it is on -- libxml2
     *   reports the element and not a column, so `Column` is `0`. **Nothing is
     *   written into the document**, so a schema's default stays out of the tree
     *   and out of the next save
     */
    JS_CFUNC_DEF("Validate", 1, xml_schema_validate),
};

#else  /* no libxml2 at build time */

static JSValue xml_missing(JSContext *ctx, const char *what)
{
    return JS_ThrowPlainError(ctx,
        "this runtime was built without libxml2, so Xml.%s cannot read XML. "
        "Install libxml2's development package and build again -- CMake finds "
        "it with pkg-config and prints which it found", what);
}

static JSValue xml_parse(JSContext *ctx, JSValueConst this_val,
                         int argc, JSValueConst *argv)
{
    return xml_missing(ctx, "Parse");
}

static JSValue xml_parse_bytes(JSContext *ctx, JSValueConst this_val,
                               int argc, JSValueConst *argv)
{
    return xml_missing(ctx, "ParseBytes");
}

static JSValue xml_stringify(JSContext *ctx, JSValueConst this_val,
                             int argc, JSValueConst *argv)
{
    return xml_missing(ctx, "Stringify");
}

static JSValue xml_element(JSContext *ctx, JSValueConst this_val,
                           int argc, JSValueConst *argv)
{
    return xml_missing(ctx, "Element");
}

static JSValue xml_schema(JSContext *ctx, JSValueConst this_val,
                          int argc, JSValueConst *argv)
{
    return xml_missing(ctx, "Schema");
}

#endif

/* ------------------------------------------------------------------ global */

void bta_xml_init(JSContext *ctx, JSValue global)
{
#ifdef BTA_HAVE_LIBXML
    JSRuntime *rt = JS_GetRuntime(ctx);

    /*
     * Once, on the thread this is first called from -- which is the main thread,
     * because `install_globals` runs before any `Task` exists. A worker calls
     * this again and it is a no-op there; libxml2 is thread-safe per document
     * once its parser tables are up, and this is what puts them up.
     */
    xmlInitParser();

    JS_NewClassID(rt, &bta_xml_doc_class_id);
    JS_NewClass(rt, bta_xml_doc_class_id, &xml_doc_class);
    JS_NewClassID(rt, &bta_xml_node_class_id);
    JS_NewClass(rt, bta_xml_node_class_id, &xml_node_class);
    JS_NewClassID(rt, &bta_xml_schema_class_id);
    JS_NewClass(rt, bta_xml_schema_class_id, &xml_schema_class);

    JSValue doc_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, doc_proto, xml_doc_props,
                               G_N_ELEMENTS(xml_doc_props));
    JS_SetClassProto(ctx, bta_xml_doc_class_id, doc_proto);

    JSValue node_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, node_proto, xml_node_props,
                               G_N_ELEMENTS(xml_node_props));
    JS_SetClassProto(ctx, bta_xml_node_class_id, node_proto);

    JSValue schema_proto = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, schema_proto, xml_schema_props,
                               G_N_ELEMENTS(xml_schema_props));
    JS_SetClassProto(ctx, bta_xml_schema_class_id, schema_proto);
#endif

    JSValue xml = JS_NewObject(ctx);

    /* Parse(text) -> XmlDocument
     *   the document, or a `SyntaxError` naming línea and columna
     */
    JS_SetPropertyStr(ctx, xml, "Parse",
                      JS_NewCFunction(ctx, xml_parse, "Parse", 1));
    /* ParseBytes(bytes) -> XmlDocument
     *   the same, and the declaration's encoding is honoured — what
     *   `File.LoadXml` uses
     */
    JS_SetPropertyStr(ctx, xml, "ParseBytes",
                      JS_NewCFunction(ctx, xml_parse_bytes, "ParseBytes", 1));
    /* Stringify(node) -> string
     *   the canonical text: declaration, indented by two, one trailing
     *   newline. A detached element is written with a document of its own
     */
    JS_SetPropertyStr(ctx, xml, "Stringify",
                      JS_NewCFunction(ctx, xml_stringify, "Stringify", 1));
    /* Element(name) -> XmlNode
     *   a detached element; its own tree, not in any document
     */
    JS_SetPropertyStr(ctx, xml, "Element",
                      JS_NewCFunction(ctx, xml_element, "Element", 1));
    /* Schema(source) -> XmlSchema
     *   compiles an XSD **once** -- from its text, a document or an element in
     *   one -- so a file can be checked as often as it arrives. A schema that
     *   includes or imports another document is refused, because compiling it
     *   would fetch a file or an URL from inside what is meant to be a check;
     *   `Validate` is the question and it never writes to the document
     */
    JS_SetPropertyStr(ctx, xml, "Schema",
                      JS_NewCFunction(ctx, xml_schema, "Schema", 1));
#ifdef BTA_HAVE_LIBXML
    /* Available
     *   whether this build has libxml2; the verbs refuse with a sentence when
     *   it does not
     */
    JS_SetPropertyStr(ctx, xml, "Available", JS_NewBool(ctx, true));
#else
    /* Available
     *   whether this build has libxml2; the verbs refuse with a sentence when
     *   it does not
     */
    JS_SetPropertyStr(ctx, xml, "Available", JS_NewBool(ctx, false));
#endif
    JS_SetPropertyStr(ctx, global, "Xml", xml);
}
