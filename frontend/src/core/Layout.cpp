#include "core/Layout.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <queue>

namespace visio::core {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Graph {
    int n = 0;
    std::vector<std::vector<int>> adj;
};

Graph buildGraph(int n, const std::vector<std::pair<int, int>>& edges)
{
    Graph g;
    g.n = n;
    g.adj.resize(n);
    for (const auto& [a, b] : edges) {
        if (a == b || a < 0 || b < 0 || a >= n || b >= n)
            continue;
        g.adj[a].push_back(b);
        g.adj[b].push_back(a);
    }
    for (auto& list : g.adj) { // dedupe, deterministic order
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    return g;
}

// Connected components, each listed in node-index order.
std::vector<std::vector<int>> components(const Graph& g)
{
    std::vector<int> comp(g.n, -1);
    std::vector<std::vector<int>> out;
    for (int s = 0; s < g.n; ++s) {
        if (comp[s] >= 0)
            continue;
        std::vector<int> members;
        std::queue<int> q;
        q.push(s);
        comp[s] = int(out.size());
        while (!q.empty()) {
            const int v = q.front();
            q.pop();
            members.push_back(v);
            for (int w : g.adj[v])
                if (comp[w] < 0) {
                    comp[w] = int(out.size());
                    q.push(w);
                }
        }
        std::sort(members.begin(), members.end());
        out.push_back(std::move(members));
    }
    return out;
}

// BFS from root: (order of discovery, depth, parent).
struct Bfs {
    std::vector<int> order;
    std::vector<int> depth;
    std::vector<int> parent;
};

Bfs bfs(const Graph& g, int root);

// The network's core: the centre of a longest shortest path (two BFS sweeps,
// near-linear), preferring the best-connected node among the middle ones.
// The most-linked node alone is often a distribution switch with many access
// ports, not the core.
int rootOf(const Graph& g, const std::vector<int>& members)
{
    if (members.size() <= 2) {
        int best = members.front();
        for (int v : members)
            if (g.adj[v].size() > g.adj[best].size())
                best = v;
        return best;
    }
    auto farthest = [&](const Bfs& b) {
        int far = b.order.front();
        for (int v : b.order)
            if (b.depth[v] > b.depth[far])
                far = v;
        return far;
    };
    const int u = farthest(bfs(g, members.front()));
    const Bfs fromU = bfs(g, u);
    const int v = farthest(fromU);
    std::vector<int> path;
    for (int x = v; x >= 0; x = fromU.parent[x])
        path.push_back(x);
    // The middle (one or two nodes); the better connected wins, then the lower index.
    const int a = path[(path.size() - 1) / 2], b = path[path.size() / 2];
    if (g.adj[a].size() != g.adj[b].size())
        return g.adj[a].size() > g.adj[b].size() ? a : b;
    return std::min(a, b);
}

Bfs bfs(const Graph& g, int root)
{
    Bfs b;
    b.depth.assign(g.n, -1);
    b.parent.assign(g.n, -1);
    std::queue<int> q;
    q.push(root);
    b.depth[root] = 0;
    while (!q.empty()) {
        const int v = q.front();
        q.pop();
        b.order.push_back(v);
        for (int w : g.adj[v])
            if (b.depth[w] < 0) {
                b.depth[w] = b.depth[v] + 1;
                b.parent[w] = v;
                q.push(w);
            }
    }
    return b;
}

// A laid-out component: positions (top-left) relative to its own box.
struct Block {
    std::vector<int> members;
    std::vector<Point> pos; // parallel to members
    double w = 0.0;
    double h = 0.0;
};

void normalise(Block& b, const std::vector<LayoutNode>& nodes)
{
    double l = 1e300, t = 1e300, r = -1e300, bt = -1e300;
    for (size_t i = 0; i < b.members.size(); ++i) {
        const LayoutNode& n = nodes[b.members[i]];
        l = std::min(l, b.pos[i].x);
        t = std::min(t, b.pos[i].y);
        r = std::max(r, b.pos[i].x + n.w);
        bt = std::max(bt, b.pos[i].y + n.h);
    }
    for (Point& p : b.pos) {
        p.x -= l;
        p.y -= t;
    }
    b.w = r - l;
    b.h = bt - t;
}

// ---- hierarchy -------------------------------------------------------------

Block hierarchy(const Graph& g, const std::vector<int>& members, const std::vector<LayoutNode>& nodes,
                const LayoutOptions& opt, bool leftRight)
{
    // Work in "breadth" (along a layer) / "depth" (across layers) coordinates.
    auto breadth = [&](int v) { return leftRight ? nodes[v].h : nodes[v].w; };
    auto depthSize = [&](int v) { return leftRight ? nodes[v].w : nodes[v].h; };

    const Bfs b = bfs(g, rootOf(g, members));
    int layersCount = 0;
    for (int v : b.order)
        layersCount = std::max(layersCount, b.depth[v] + 1);
    std::vector<std::vector<int>> layers(layersCount);
    for (int v : b.order) // discovery order: children near their parents
        layers[b.depth[v]].push_back(v);

    // Barycentre sweeps: order each layer by its neighbours' positions in the
    // layer above (down sweep) / below (up sweep).
    std::vector<double> rank(g.n, 0.0);
    auto renumber = [&](const std::vector<int>& layer) {
        for (size_t i = 0; i < layer.size(); ++i)
            rank[layer[i]] = double(i);
    };
    for (const auto& layer : layers)
        renumber(layer);
    auto sweep = [&](int l, int ref) {
        std::vector<std::pair<double, int>> keyed;
        keyed.reserve(layers[l].size());
        for (int v : layers[l]) {
            double sum = 0.0;
            int count = 0;
            for (int w : g.adj[v])
                if (b.depth[w] == ref) {
                    sum += rank[w];
                    ++count;
                }
            keyed.push_back({count ? sum / count : rank[v], v});
        }
        std::stable_sort(keyed.begin(), keyed.end(),
                         [](const auto& x, const auto& y) { return x.first < y.first; });
        for (size_t i = 0; i < keyed.size(); ++i)
            layers[l][i] = keyed[i].second;
        renumber(layers[l]);
    };
    for (int pass = 0; pass < 4; ++pass) {
        for (int l = 1; l < layersCount; ++l)
            sweep(l, l - 1);
        for (int l = layersCount - 2; l >= 0; --l)
            sweep(l, l + 1);
    }

    // Rows: a layer wider than maxPerRow wraps into several rows.
    Block block;
    block.members.reserve(members.size());
    double y = 0.0;
    const int perRow = std::max(1, opt.maxPerRow);
    std::vector<std::pair<std::vector<int>, double>> rows; // row, its depth position
    for (int l = 0; l < layersCount; ++l) {
        const auto& layer = layers[l];
        for (size_t start = 0; start < layer.size(); start += size_t(perRow)) {
            std::vector<int> row(layer.begin() + long(start),
                                 layer.begin() + long(std::min(layer.size(), start + size_t(perRow))));
            double rowDepth = 0.0;
            for (int v : row)
                rowDepth = std::max(rowDepth, depthSize(v));
            rows.push_back({row, y});
            const bool lastOfLayer = start + size_t(perRow) >= layer.size();
            y += rowDepth + (lastOfLayer ? opt.gapY : opt.gapY / 2.0);
        }
    }
    // Centre every row on the widest one.
    double widest = 0.0;
    std::vector<double> widths;
    for (const auto& [row, rowY] : rows) {
        double w = 0.0;
        for (int v : row)
            w += breadth(v) + opt.gapX;
        widths.push_back(w - opt.gapX);
        widest = std::max(widest, w - opt.gapX);
    }
    for (size_t r = 0; r < rows.size(); ++r) {
        double x = (widest - widths[r]) / 2.0;
        for (int v : rows[r].first) {
            const double d = rows[r].second;
            block.members.push_back(v);
            block.pos.push_back(leftRight ? Point{d, x} : Point{x, d});
            x += breadth(v) + opt.gapX;
        }
    }
    normalise(block, nodes);
    return block;
}

// ---- radial ----------------------------------------------------------------

Block radial(const Graph& g, const std::vector<int>& members, const std::vector<LayoutNode>& nodes,
             const LayoutOptions& opt)
{
    const int root = rootOf(g, members);
    const Bfs b = bfs(g, root);
    std::vector<std::vector<int>> children(g.n);
    for (int v : b.order)
        if (b.parent[v] >= 0)
            children[b.parent[v]].push_back(v);
    // Leaves per subtree (wedge sizes), bottom-up.
    std::vector<double> leaves(g.n, 1.0);
    for (auto it = b.order.rbegin(); it != b.order.rend(); ++it) {
        const int v = *it;
        if (!children[v].empty()) {
            leaves[v] = 0.0;
            for (int c : children[v])
                leaves[v] += leaves[c];
        }
    }
    // Ring radii: far enough apart, and each ring long enough for its nodes.
    int maxDepth = 0;
    double maxSize = 0.0;
    for (int v : members) {
        maxDepth = std::max(maxDepth, b.depth[v]);
        maxSize = std::max(maxSize, std::hypot(nodes[v].w, nodes[v].h));
    }
    std::vector<double> angle(g.n, 0.0);
    std::vector<std::pair<double, double>> wedge(g.n, {0.0, 2.0 * kPi});
    for (int v : b.order) {
        double start = wedge[v].first;
        const double span = wedge[v].second - wedge[v].first;
        for (int c : children[v]) {
            const double share = span * leaves[c] / std::max(1.0, leaves[v]);
            wedge[c] = {start, start + share};
            angle[c] = start + share / 2.0;
            start += share;
        }
    }
    // Ring radii: apart from the previous ring, and large enough that every node
    // fits inside its own wedge (a small wedge needs a large ring).
    std::vector<double> radius(maxDepth + 1, 0.0);
    std::vector<double> needed(maxDepth + 1, 0.0);
    for (int v : members)
        if (b.depth[v] > 0) {
            const double span = std::max(1e-6, wedge[v].second - wedge[v].first);
            needed[b.depth[v]] = std::max(needed[b.depth[v]], (std::hypot(nodes[v].w, nodes[v].h) + opt.gapX) / span);
        }
    for (int d = 1; d <= maxDepth; ++d)
        radius[d] = std::max(radius[d - 1] + maxSize + opt.gapY / 2.0, needed[d]);
    Block block;
    for (int v : b.order) {
        const double r = radius[b.depth[v]];
        block.members.push_back(v);
        block.pos.push_back({r * std::cos(angle[v]) - nodes[v].w / 2.0, r * std::sin(angle[v]) - nodes[v].h / 2.0});
    }
    normalise(block, nodes);
    return block;
}

// ---- circular ----------------------------------------------------------------

Block circular(const Graph& g, const std::vector<int>& members, const std::vector<LayoutNode>& nodes,
               const LayoutOptions& opt)
{
    // Depth-first order keeps linked nodes next to each other on the circle.
    std::vector<int> order;
    std::vector<char> seen(g.n, 0);
    std::vector<int> stack{rootOf(g, members)};
    while (!stack.empty()) {
        const int v = stack.back();
        stack.pop_back();
        if (seen[v])
            continue;
        seen[v] = 1;
        order.push_back(v);
        for (auto it = g.adj[v].rbegin(); it != g.adj[v].rend(); ++it)
            if (!seen[*it])
                stack.push_back(*it);
    }
    double perimeter = 0.0;
    for (int v : order)
        perimeter += std::max(nodes[v].w, nodes[v].h) + opt.gapX;
    const double r = std::max(perimeter / (2.0 * kPi), 1.0);
    Block block;
    double a = -kPi / 2.0; // start at the top
    for (int v : order) {
        const double step = (std::max(nodes[v].w, nodes[v].h) + opt.gapX) / r;
        a += step / 2.0;
        block.members.push_back(v);
        block.pos.push_back({r * std::cos(a) - nodes[v].w / 2.0, r * std::sin(a) - nodes[v].h / 2.0});
        a += step / 2.0;
    }
    normalise(block, nodes);
    return block;
}

// ---- grid ------------------------------------------------------------------

Block gridOf(const std::vector<int>& order, const std::vector<LayoutNode>& nodes, const LayoutOptions& opt)
{
    double cellW = 0.0, cellH = 0.0;
    for (int v : order) {
        cellW = std::max(cellW, nodes[v].w);
        cellH = std::max(cellH, nodes[v].h);
    }
    const int cols = std::max(1, int(std::ceil(std::sqrt(double(order.size())))));
    Block block;
    for (size_t i = 0; i < order.size(); ++i) {
        const int v = order[i];
        const double cx = double(i % size_t(cols)) * (cellW + opt.gapX);
        const double cy = double(i / size_t(cols)) * (cellH + opt.gapY / 2.0);
        block.members.push_back(v);
        block.pos.push_back({cx + (cellW - nodes[v].w) / 2.0, cy + (cellH - nodes[v].h) / 2.0});
    }
    normalise(block, nodes);
    return block;
}

double snap(double v, double grid) { return grid > 0.0 ? std::round(v / grid) * grid : v; }

} // namespace

std::vector<Point> layoutGraph(const std::vector<LayoutNode>& nodes, const std::vector<std::pair<int, int>>& edges,
                               const LayoutOptions& opt)
{
    const int n = int(nodes.size());
    std::vector<Point> out(n, opt.origin);
    if (n == 0)
        return out;
    const Graph g = buildGraph(n, edges);

    std::vector<Block> blocks;
    std::vector<int> singles;
    for (const auto& members : components(g)) {
        if (members.size() == 1 && opt.style != LayoutStyle::Grid) {
            singles.push_back(members.front());
            continue;
        }
        switch (opt.style) {
        case LayoutStyle::HierarchyTopDown: blocks.push_back(hierarchy(g, members, nodes, opt, false)); break;
        case LayoutStyle::HierarchyLeftRight: blocks.push_back(hierarchy(g, members, nodes, opt, true)); break;
        case LayoutStyle::Radial: blocks.push_back(radial(g, members, nodes, opt)); break;
        case LayoutStyle::Circular: blocks.push_back(circular(g, members, nodes, opt)); break;
        case LayoutStyle::Grid: blocks.push_back(gridOf(bfs(g, rootOf(g, members)).order, nodes, opt)); break;
        }
    }
    // Largest components first; the unconnected shapes last, as one grid.
    std::stable_sort(blocks.begin(), blocks.end(),
                     [](const Block& a, const Block& b) { return a.members.size() > b.members.size(); });
    if (!singles.empty())
        blocks.push_back(gridOf(singles, nodes, opt));

    // Pack blocks in rows about as wide as the whole result is tall.
    double area = 0.0, widestBlock = 0.0;
    for (const Block& b : blocks) {
        area += (b.w + opt.gapX) * (b.h + opt.gapY);
        widestBlock = std::max(widestBlock, b.w);
    }
    const double rowLimit = std::max(widestBlock, std::sqrt(area) * 1.3);
    double x = 0.0, y = 0.0, rowH = 0.0;
    for (const Block& b : blocks) {
        if (x > 0.0 && x + b.w > rowLimit) {
            x = 0.0;
            y += rowH + opt.gapY;
            rowH = 0.0;
        }
        for (size_t i = 0; i < b.members.size(); ++i)
            out[b.members[i]] = {snap(opt.origin.x + x + b.pos[i].x, opt.grid),
                                 snap(opt.origin.y + y + b.pos[i].y, opt.grid)};
        x += b.w + opt.gapX * 2.0;
        rowH = std::max(rowH, b.h);
    }
    return out;
}

} // namespace visio::core
