#include "Fixtures.h"

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>

namespace {
using namespace bl;
using namespace route::flat;

void write(const Harness& graph, size_t index, const std::filesystem::path& folder) {
    const auto drawing = flatten(graph);
    const std::array titles{"Instrument lead", "Short drops", "Splice fan", "Return loop", "Terminal bank"};
    const auto file = folder / (std::string(trial::names[index]) + ".svg");
    std::ofstream out(file);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << std::fixed << std::setprecision(6);
    const Point area = drawing.high - drawing.low;
    const double width = std::max(230., area.x() + 28), height = area.y() + 66;
    const auto x = [&](Point p) { return p.x() - drawing.low.x() + (width - area.x()) / 2; };
    const auto y = [&](Point p) { return drawing.high.y() - p.y() + 36; };
    out << "<svg xmlns='http://www.w3.org/2000/svg' width='" << width << "mm' height='" << height
        << "mm' viewBox='0 0 " << width << " " << height << "'>\n"
        << "<title>" << titles[index] << "</title>\n"
        << "<style>text{font-family:sans-serif;fill:#17324c} .label{font-weight:bold;font-size:5px}</style>\n"
        << "<rect width='100%' height='100%' fill='#f6fafc'/>\n"
        << "<text x='14' y='18' font-size='9' font-weight='bold'>" << titles[index] << "</text>\n"
        << "<text x='" << width - 14 << "' y='18' text-anchor='end' font-size='5'>HARNESS   /   0" << index + 1
        << "</text>\n<path stroke='#8fa8b9' stroke-width='0.4' d='M14 24H" << width - 14 << "'/>\n";
    for (const auto& line : drawing.lines) {
        const auto& edge = graph.segments.at(line.segment);
        out << "<polyline fill='none' stroke='" << (line.to.empty() ? "#a54a0b" : "#305579")
            << "' stroke-linejoin='round' stroke-width='" << edge.diameter << "' points='";
        for (Point p : line.points) out << x(p) << "," << y(p) << " ";
        out << "'><title>" << line.segment << " · " << std::setprecision(1) << edge.length << " mm</title></polyline>\n"
            << std::setprecision(6);
        if (line.to.empty()) {
            const auto& p = line.points.back();
            out << "<circle cx='" << x(p) << "' cy='" << y(p) << "' r='2.5' fill='#a54a0b'/>\n"
                << "<text x='" << x(p) << "' y='" << y(p) + 1.1
                << "' style='fill:white' text-anchor='middle' font-size='3.2'>A</text>\n";
        }
    }
    int connectors = 0;
    for (const auto& [id, p] : drawing.positions) {
        const Node& node = graph.nodes.at(id);
        if (node.kind == Node::Connector) {
            ++connectors;
            const auto w = node.size.x(), h = node.size.y();
            out << "<g transform='translate(" << x(p) << " " << y(p) << ")'>"
                << "<rect x='" << -w / 2 + 0.3 << "' y='" << -h / 2 + 0.3 << "' width='" << w - 0.6
                << "' height='" << h - 0.6 << "' rx='1.5' fill='white' stroke='#126566' stroke-width='0.6'/>"
                << "<text text-anchor='middle' y='-1.4' class='label'>" << id << "</text>"
                << "<path d='M" << -w / 2 << " 1h" << w << "' stroke='#81adab' stroke-width='0.4'/>"
                << "<text text-anchor='middle' y='6' font-size='3.4'>Pins 1–4</text></g>\n";
        } else {
            out << "<circle cx='" << x(p) << "' cy='" << y(p) << "' r='" << node.size.x() / 2
                << "' fill='" << (node.kind == Node::Splice ? "#a54a0b" : "#147276") << "'/>\n";
        }
    }
    out << "<text x='14' y='" << height - 10 << "' font-size='5'>" << connectors
        << " connectors · full size · mm" << (index == 3 ? " · A joins A" : "") << "</text>\n</svg>\n";
    out.close();
    std::cout << file << "  " << connectors << " connectors, " << drawing.lines.size() << " lines\n";
}
} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    try {
        for (size_t i = 0; i < bl::trial::names.size(); ++i) write(bl::trial::loom(int(i)), i, argv[1]);
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
