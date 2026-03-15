#include <zim/archive.h>
#include <zim/item.h>

#include <gumbo.h>

#include <iostream>
#include <string>

#include <queue>
#include <stack>
#include <unordered_set>
#include <unordered_map>

typedef zim::entry_index_type id_t;

using namespace std;

struct process_item
{
    id_t id;
    id_t parent;
    int depth;
};

struct graph
{
    unordered_map<id_t, vector<id_t>> adj;
    unordered_set<id_t> seen;
    unordered_set<id_t> humans;
    queue<process_item> to_process;
};

string url_decode(const string &str)
{
    string result;
    result.reserve(str.size());

    for (size_t i = 0; i < str.size(); ++i)
    {
        if (str[i] == '%' && i + 2 < str.size() &&
            isxdigit(str[i + 1]) &&
            isxdigit(str[i + 2]))
        {

            string hex = str.substr(i + 1, 2);
            char decoded = static_cast<char>(stoi(hex, nullptr, 16));
            result += decoded;
            i += 2;
        }
        else if (str[i] == '_')
        {
            result += ' '; // common in query strings
        }
        else
        {
            result += str[i];
        }
    }

    return result;
}
string clean_url(string input)
{
    // Strip fragment
    size_t hash_pos = input.find('#');
    if (hash_pos != string_view::npos)
        input = input.substr(0, hash_pos);

    return url_decode(input);
}

bool parse(GumboNode *node, id_t parent_id, graph &g, stack<string> &children_links)
{
    if (node->type != GUMBO_NODE_ELEMENT)
        return false;

    GumboElement *element = &node->v.element;

    bool human = false;

    // Cherche <th>
    if (element->tag == GUMBO_TAG_TH)
    {

        // Cherche attribut scope="row"
        GumboAttribute *attr =
            gumbo_get_attribute(&element->attributes, "scope");

        if (attr && std::string(attr->value) == "row")
        {

            std::stack<GumboNode *> nodes_to_visit;

            // Ajouter les enfants initiaux
            for (unsigned int i = 0; i < element->children.length; ++i)
            {
                nodes_to_visit.push(
                    static_cast<GumboNode *>(element->children.data[i]));
            }

            while (!nodes_to_visit.empty())
            {
                GumboNode *current = nodes_to_visit.top();
                nodes_to_visit.pop();

                if (current->type == GUMBO_NODE_TEXT)
                {
                    std::string text = current->v.text.text;

                    if (text.find("Naissance") != std::string::npos ||
                        text.find("naissance") != std::string::npos)
                    {

                        human = true;
                    }
                }

                if (current->type == GUMBO_NODE_ELEMENT)
                {
                    GumboElement *child_elem = &current->v.element;

                    for (unsigned int i = 0; i < child_elem->children.length; ++i)
                    {
                        nodes_to_visit.push(
                            static_cast<GumboNode *>(child_elem->children.data[i]));
                    }
                }
            }
        }
    }
    else if (element->tag == GUMBO_TAG_A)
    {
        // Cherche attribut href
        GumboAttribute *attr =
            gumbo_get_attribute(&element->attributes, "href");

        if (attr)
        {
            std::string href = attr->value;

            // verif démare pas par # ou http

            if (!href.empty() && href[0] != '#' && href.find("http") != 0)
            {
                children_links.push(href);
            }
        }
    }

    // Parcours récursif
    GumboVector *children = &element->children;
    for (unsigned int i = 0; i < children->length; ++i)
    {
        if (parse(static_cast<GumboNode *>(children->data[i]), parent_id, g, children_links))
            human = true;
    }
    return human;
}

int main(int argc, char **argv)
{

    // Load --depth <depth>

    int max_depth = 1;
    for (int i = 1; i < argc; ++i)
    {
        if (std::string(argv[i]) == "--depth" && i + 1 < argc)
        {
            max_depth = std::stoi(argv[i + 1]);
            break;
        }
    }

    graph g;
    unordered_map<string, id_t> title_cache;
    title_cache.reserve(50000);
    g.adj.reserve(10000);
    g.seen.reserve(10000);
    g.humans.reserve(5000);

    zim::Archive archive("wiki.zim");

    auto entry = archive.getEntryByTitle("Freddie Mercury");
    while (entry.isRedirect())
        entry = entry.getRedirectEntry();

    zim::Item item = entry.getItem();

    g.to_process.push({item.getIndex(), 0, 0});

    int iter_idx = 0;
    do
    {
        auto current_process = g.to_process.front();
        g.to_process.pop();

        // Si déjà vu → on n'analyse pas à nouveau
        if (g.seen.find(current_process.id) != g.seen.end())
        {
            if (g.humans.find(current_process.id) != g.humans.end() &&
                current_process.parent != 0)
            {
                g.adj[current_process.parent].push_back(current_process.id);
            }

            continue;
        }

        auto entry = archive.getEntryByPath(current_process.id);
        while (entry.isRedirect())
            entry = entry.getRedirectEntry();
        auto item = entry.getItem();

        item = entry.getItem();

        auto blob = item.getData();
        GumboOutput *output = gumbo_parse(blob.data());

        stack<string> children_links = {};
        auto is_human = parse(output->root, item.getIndex(), g, children_links);
        g.seen.insert(current_process.id);

        if (is_human)
        {
            if (current_process.parent != 0)
                g.adj[current_process.parent].push_back(current_process.id);

            g.humans.insert(current_process.id);

            while (!children_links.empty())
            {
                std::string link = clean_url(children_links.top());
                children_links.pop();

                if (archive.hasEntryByTitle(link))
                {
                    auto entry_child = archive.getEntryByTitle(link);
                    while (entry_child.isRedirect())
                        entry_child = entry_child.getRedirectEntry();

                    id_t child_id = entry_child.getIndex();

                    if (current_process.depth < max_depth &&
                        g.seen.find(child_id) == g.seen.end())
                    {
                        g.to_process.push({child_id, current_process.id, current_process.depth + 1});
                    }
                }
            }
        }
        gumbo_destroy_output(&kGumboDefaultOptions, output);

        // progress:

        iter_idx++;
        if (iter_idx % 25 == 0)
            cerr << "Progress: " << g.to_process.size() << " items to process, depth = " << current_process.depth << "\n";
    } while (g.to_process.size() > 0);

    cerr << "resultat: " << g.seen.size() << " entrées traitées\n";
    cerr << "Graphe construit avec " << g.adj.size() << " noeuds parents\n";

    cout << "Digraph{\n";
    for (const auto &[parent, children] : g.adj)
    {
        for (const auto &child : children)
        {
            auto parent_entry = archive.getEntryByPath(parent);
            auto child_entry = archive.getEntryByPath(child);
            cout << "    \"" << parent_entry.getTitle() << "\" -> \"" << child_entry.getTitle() << "\"\n";
        }
    }
    cout << "}\n";

    return 0;
}