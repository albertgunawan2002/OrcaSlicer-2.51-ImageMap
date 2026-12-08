#include "FilamentLibraryDialog.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <ctime>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <sstream>

#include <boost/filesystem.hpp>
#include <boost/log/trivial.hpp>
#include <nlohmann/json.hpp>

#include <Eigen/Dense>

#include <wx/bitmap.h>
#include <wx/bmpbuttn.h>
#include <wx/graphics.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/clrpicker.h>
#include <wx/dataview.h>
#include <wx/dcmemory.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include "GUI_App.hpp"
#include "I18N.hpp"
#include "Plater.hpp"
#include "slic3r/Utils/NetworkAgent.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/Preset.hpp"
#include "libslic3r/PresetBundle.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Utils.hpp"

namespace Slic3r {
namespace GUI {

namespace {

const std::string kHiddenCondition = "false"; // compatible with no printer: never listed, never selected

std::string local_library_path() { return (boost::filesystem::path(data_dir()) / "filament_library.json").string(); }

std::string read_local_library()
{
    std::ifstream in(local_library_path(), std::ios::binary);
    if (!in)
        return {};
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void write_local_library(const std::string &json)
{
    std::ofstream out(local_library_path(), std::ios::binary | std::ios::trunc);
    if (out)
        out << json;
}

Preset *library_preset(PresetCollection &filaments)
{
    for (const Preset &preset : filaments.get_presets())
        if (preset.name == filament_library_preset_name() && !preset.is_system && !preset.is_default)
            return const_cast<Preset *>(&preset);
    return nullptr;
}

std::string current_user_id()
{
    NetworkAgent *agent = wxGetApp().getAgent();
    return agent != nullptr ? agent->get_user_id() : std::string();
}

std::vector<std::string> project_slot_colours()
{
    PresetBundle *bundle = wxGetApp().preset_bundle;
    if (bundle == nullptr)
        return {};
    const ConfigOptionStrings *opt = bundle->project_config.option<ConfigOptionStrings>("filament_colour");
    return opt != nullptr ? opt->values : std::vector<std::string>();
}

wxBitmap swatch_bitmap(const std::string &hex, int size)
{
    wxBitmap   bmp(size, size);
    wxMemoryDC dc(bmp);
    dc.SetBackground(wxBrush(wxColour(hex)));
    dc.Clear();
    dc.SetPen(wxPen(wxColour(128, 128, 128)));
    dc.SetBrush(*wxTRANSPARENT_BRUSH);
    dc.DrawRectangle(0, 0, size, size);
    dc.SelectObject(wxNullBitmap);
    return bmp;
}

// A toolhead nozzle outline (heater block, neck, tip) with the slot's colour in the block and its tool name on it.
wxBitmap nozzle_bitmap(wxWindow *window, const std::string &hex, const wxString &label)
{
    const int w = window->FromDIP(44), h = window->FromDIP(58);
    wxBitmap   bmp(w, h);
    wxMemoryDC dc(bmp);
    dc.SetBackground(wxBrush(window->GetBackgroundColour()));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
    if (gc) {
        const double  s = window->FromDIP(10) / 10.0;
        const wxColour fill(hex);
        const wxColour outline(170, 170, 170);
        gc->SetPen(wxPen(outline, std::max(1, window->FromDIP(2))));
        // tip and neck first, so the block's outline sits on top
        wxGraphicsPath tip = gc->CreatePath();
        tip.MoveToPoint(13 * s, 37 * s);
        tip.AddLineToPoint(31 * s, 37 * s);
        tip.AddLineToPoint(24 * s, 52 * s);
        tip.AddLineToPoint(20 * s, 52 * s);
        tip.CloseSubpath();
        gc->SetBrush(wxBrush(wxColour(90, 90, 90)));
        gc->FillPath(tip);
        gc->StrokePath(tip);
        gc->DrawRectangle(17 * s, 31 * s, 10 * s, 6 * s);
        gc->SetBrush(wxBrush(fill));
        gc->DrawRoundedRectangle(4 * s, 3 * s, 36 * s, 28 * s, 4 * s);
        const double luminance = 0.299 * fill.Red() + 0.587 * fill.Green() + 0.114 * fill.Blue();
        wxFont font = window->GetFont().Bold();
        font.SetPointSize(font.GetPointSize() + 1);
        gc->SetFont(font, luminance > 140. ? *wxBLACK : *wxWHITE);
        double tw = 0., th = 0.;
        gc->GetTextExtent(label, &tw, &th);
        gc->DrawText(label, (4 + 18) * s - tw / 2., (3 + 14) * s - th / 2.);
    }
    gc.reset();
    dc.SelectObject(wxNullBitmap);
    return bmp;
}

// Set one slot's colour the way the colour picker next to the slot does.
void apply_colour_to_slot(size_t slot, const std::string &hex)
{
    PresetBundle *bundle = wxGetApp().preset_bundle;
    if (bundle == nullptr)
        return;
    DynamicPrintConfig &cfg = bundle->project_config;
    auto *color_head = static_cast<ConfigOptionStrings *>(cfg.option("filament_colour")->clone());
    auto *color_pack = static_cast<ConfigOptionStrings *>(cfg.option("filament_multi_colour")->clone());
    auto *color_type = static_cast<ConfigOptionStrings *>(cfg.option("filament_colour_type")->clone());
    if (slot >= color_head->values.size()) color_head->values.resize(slot + 1, "#FFFFFF");
    if (slot >= color_pack->values.size()) color_pack->values.resize(slot + 1);
    if (slot >= color_type->values.size()) color_type->values.resize(slot + 1, "1");
    color_head->values[slot] = hex;
    color_pack->values[slot] = hex;
    DynamicPrintConfig new_cfg;
    new_cfg.set_key_value("filament_colour", color_head);
    new_cfg.set_key_value("filament_colour_type", color_type);
    new_cfg.set_key_value("filament_multi_colour", color_pack);
    cfg.apply(new_cfg);
    wxGetApp().plater()->on_config_change(new_cfg);
    wxCommandEvent *evt = new wxCommandEvent(EVT_FILAMENT_COLOR_CHANGED);
    evt->SetInt(int(slot));
    wxQueueEvent(wxGetApp().plater(), evt);
}

void refresh_sidebar_after_colour_change()
{
    sync_filament_library_to_project();
    Plater *plater = wxGetApp().plater();
    if (plater == nullptr)
        return;
    plater->sidebar().update_presets(Preset::TYPE_FILAMENT);
    plater->sidebar().update_texture_mapping_panel();
}

// ---- Colour maths for "Suggest best set" -------------------------------------------------------------------------
using Rgb = Eigen::Vector3d; // linear RGB, 0..1

double srgb_to_linear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }

Rgb hex_to_linear(const std::string &hex)
{
    const std::string h = filament_library_normalize_color(hex);
    return Rgb(srgb_to_linear(std::stoi(h.substr(1, 2), nullptr, 16) / 255.0),
               srgb_to_linear(std::stoi(h.substr(3, 2), nullptr, 16) / 255.0),
               srgb_to_linear(std::stoi(h.substr(5, 2), nullptr, 16) / 255.0));
}

Eigen::Vector3d linear_to_oklab(const Rgb &c)
{
    const double l = std::cbrt(0.4122214708 * c.x() + 0.5363325363 * c.y() + 0.0514459929 * c.z());
    const double m = std::cbrt(0.2119034982 * c.x() + 0.6806995451 * c.y() + 0.1073969566 * c.z());
    const double s = std::cbrt(0.0883024619 * c.x() + 0.2817188376 * c.y() + 0.6299787005 * c.z());
    return { 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
             0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s };
}

struct ColourSample
{
    Rgb             linear;
    Eigen::Vector3d lab;
    double          weight;
};

// Texture colours of the model, area weighted and binned (4 bits per channel), heaviest bins first.
std::vector<ColourSample> model_colour_samples(size_t max_bins)
{
    std::map<int, std::pair<Eigen::Vector3d, double>> bins;
    for (const ModelObject *object : wxGetApp().model().objects)
        for (const ModelVolume *volume : object->volumes) {
            if (volume == nullptr || !volume->is_model_part() || !volume->has_texture_mapping_color_data())
                continue;
            std::vector<ColorFacetTriangle> facets;
            volume->texture_mapping_color_facets.get_facet_triangles(*volume, facets);
            for (const ColorFacetTriangle &facet : facets) {
                const double area = 0.5 * double((facet.vertices[1] - facet.vertices[0]).cross(facet.vertices[2] - facet.vertices[0]).norm());
                if (!(area > 0.))
                    continue;
                const int r = int((facet.rgba >> 24) & 0xFFu), g = int((facet.rgba >> 16) & 0xFFu), b = int((facet.rgba >> 8) & 0xFFu);
                auto &bin = bins[((r >> 4) << 8) | ((g >> 4) << 4) | (b >> 4)];
                bin.first += area * Eigen::Vector3d(r, g, b);
                bin.second += area;
            }
        }
    std::vector<ColourSample> out;
    for (const auto &[key, bin] : bins) {
        const Eigen::Vector3d srgb = bin.first / (255.0 * bin.second);
        const Rgb lin(srgb_to_linear(srgb.x()), srgb_to_linear(srgb.y()), srgb_to_linear(srgb.z()));
        out.push_back({ lin, linear_to_oklab(lin), bin.second });
    }
    std::sort(out.begin(), out.end(), [](const ColourSample &a, const ColourSample &b) { return a.weight > b.weight; });
    if (out.size() > max_bins)
        out.resize(max_bins);
    return out;
}

// Closest mix of the given filaments to a target, as layered filaments roughly mix: a weighted average in linear RGB.
// Exact for up to 4 filaments: the best point of every face of their simplex.
Rgb closest_mix(const std::vector<Rgb> &colours, const Rgb &target)
{
    const size_t n = colours.size();
    Rgb          best = colours.front();
    double       best_d = std::numeric_limits<double>::max();
    for (unsigned mask = 1; mask < (1u << n); ++mask) {
        std::vector<Rgb> pts;
        for (size_t i = 0; i < n; ++i)
            if (mask & (1u << i))
                pts.push_back(colours[i]);
        Rgb candidate = pts.front();
        if (pts.size() > 1) {
            const size_t   k = pts.size() - 1;
            Eigen::MatrixXd A(3, k);
            for (size_t j = 0; j < k; ++j)
                A.col(j) = pts[j + 1] - pts[0];
            const Eigen::VectorXd a = A.colPivHouseholderQr().solve(target - pts[0]);
            if ((a.array() < -1e-9).any() || a.sum() > 1. + 1e-9)
                continue; // the best point of this face's plane lies outside it; a smaller face covers that case
            candidate = pts[0] + A * a;
        }
        const double d = (candidate - target).squaredNorm();
        if (d < best_d) {
            best_d = d;
            best   = candidate;
        }
    }
    return best;
}

struct Suggestion
{
    std::vector<size_t> entries; // indices into the library
    double              error { 0. };
};

std::vector<Suggestion> suggest_sets(const std::vector<FilamentLibraryEntry> &library, size_t set_size, size_t max_results)
{
    std::vector<size_t> candidates;
    for (size_t i = 0; i < library.size(); ++i)
        if (library[i].in_stock)
            candidates.push_back(i);
    const std::vector<ColourSample> samples = model_colour_samples(220);
    if (samples.empty() || candidates.size() < 2)
        return {};
    set_size = std::min(set_size, candidates.size());

    std::vector<Rgb> linear(library.size());
    for (size_t i = 0; i < library.size(); ++i)
        linear[i] = hex_to_linear(library[i].color);

    // Too many spools to try every set: keep the ones closest to a lot of the model's colours.
    constexpr size_t kMaxCandidates = 14;
    if (candidates.size() > kMaxCandidates) {
        std::vector<std::pair<double, size_t>> usefulness;
        for (size_t idx : candidates) {
            const Eigen::Vector3d lab = linear_to_oklab(linear[idx]);
            double score = 0.;
            for (const ColourSample &s : samples)
                score += s.weight * std::max(0., 1. - (lab - s.lab).norm() / 0.35);
            usefulness.emplace_back(-score, idx);
        }
        std::sort(usefulness.begin(), usefulness.end());
        candidates.clear();
        for (size_t i = 0; i < kMaxCandidates; ++i)
            candidates.push_back(usefulness[i].second);
    }

    double total_weight = 0.;
    for (const ColourSample &s : samples)
        total_weight += s.weight;

    std::vector<Suggestion> results;
    std::vector<size_t>     pick(set_size);
    for (size_t i = 0; i < set_size; ++i)
        pick[i] = i;
    for (;;) {
        std::vector<Rgb> colours;
        for (size_t p : pick)
            colours.push_back(linear[candidates[p]]);
        double error = 0.;
        for (const ColourSample &s : samples)
            error += s.weight * (linear_to_oklab(closest_mix(colours, s.linear)) - s.lab).norm();
        Suggestion suggestion;
        for (size_t p : pick)
            suggestion.entries.push_back(candidates[p]);
        suggestion.error = error / std::max(total_weight, 1e-12);
        results.push_back(std::move(suggestion));
        // next combination
        int i = int(set_size) - 1;
        while (i >= 0 && pick[size_t(i)] == candidates.size() - set_size + size_t(i))
            --i;
        if (i < 0)
            break;
        ++pick[size_t(i)];
        for (size_t j = size_t(i) + 1; j < set_size; ++j)
            pick[j] = pick[j - 1] + 1;
    }
    std::sort(results.begin(), results.end(), [](const Suggestion &a, const Suggestion &b) { return a.error < b.error; });
    if (results.size() > max_results)
        results.resize(max_results);
    return results;
}

} // namespace

const std::string &filament_library_preset_name()
{
    static const std::string name = "~ My filament library";
    return name;
}

std::vector<FilamentLibraryEntry> load_filament_library()
{
    PresetBundle *bundle = wxGetApp().preset_bundle;
    if (bundle != nullptr) {
        if (const Preset *preset = library_preset(bundle->filaments)) {
            const ConfigOptionStrings *notes = preset->config.option<ConfigOptionStrings>("filament_notes");
            if (notes != nullptr && !notes->values.empty() && !notes->values.front().empty())
                return filament_library_from_json(notes->values.front());
        }
    }
    return filament_library_from_json(read_local_library());
}

bool save_filament_library(const std::vector<FilamentLibraryEntry> &entries)
{
    const std::string json = filament_library_to_json(entries);
    write_local_library(json);

    PresetBundle *bundle = wxGetApp().preset_bundle;
    if (bundle == nullptr)
        return false;
    PresetCollection &filaments = bundle->filaments;
    const std::string user_id   = current_user_id();

    if (Preset *preset = library_preset(filaments)) {
        filaments.lock();
        preset->config.option<ConfigOptionStrings>("filament_notes", true)->values = { json };
        const Preset *parent = filaments.get_preset_parent(*preset);
        preset->save(parent != nullptr ? const_cast<DynamicPrintConfig *>(&parent->config) : nullptr);
        const bool synced_before = !preset->setting_id.empty();
        filaments.unlock();
        // Keep the server's last known time: the cloud rejects an update whose base time it doesn't know.
        filaments.set_sync_info_and_save(preset->name, preset->setting_id, synced_before ? "update" : "create",
                                         synced_before ? preset->updated_time : 0, user_id);
    } else {
        // Base it on a system filament so only the notes and the hiding condition differ from its parent.
        const Preset *parent = filaments.get_preset_base(filaments.get_selected_preset());
        if (parent == nullptr || !parent->is_system) {
            parent = nullptr;
            for (const Preset &p : filaments.get_presets())
                if (p.is_system && p.is_visible) {
                    parent = &p;
                    break;
                }
        }
        if (parent == nullptr)
            return false;
        const std::string parent_name = parent->name;
        std::vector<std::string> failures;
        const bool ok = filaments.clone_presets({ parent }, failures, [&json, &parent_name](Preset &preset, Preset::Type &) {
            preset.name = filament_library_preset_name();
            preset.inherits() = parent_name;
            preset.config.option<ConfigOptionStrings>("filament_notes", true)->values = { json };
            preset.config.option<ConfigOptionStrings>("compatible_printers", true)->values.clear();
            preset.config.option<ConfigOptionString>("compatible_printers_condition", true)->value = kHiddenCondition;
        });
        if (!ok)
            return false;
        if (Preset *created = library_preset(filaments)) {
            if (const Preset *p = filaments.find_preset(parent_name, false))
                created->base_id = p->setting_id;
            filaments.set_sync_info_and_save(created->name, std::string(), "create", 0, user_id);
        }
    }
    wxGetApp().request_user_presets_push();
    return true;
}

bool sync_filament_library_to_project()
{
    PresetBundle *bundle = wxGetApp().preset_bundle;
    if (bundle == nullptr)
        return false;
    nlohmann::json merged = nlohmann::json::object();
    const std::string current = bundle->project_config.has("filament_transmission_distances") ?
                                    bundle->project_config.opt_string("filament_transmission_distances") :
                                    std::string();
    // Keep only real "#RRGGBB" -> TD pairs, so a damaged value in an older project cannot linger.
    auto merge_from = [&merged](const std::string &text) {
        if (text.empty())
            return;
        try {
            const nlohmann::json parsed = nlohmann::json::parse(text);
            if (!parsed.is_object())
                return;
            for (auto it = parsed.begin(); it != parsed.end(); ++it) {
                const std::string key = it.key();
                if (key.size() != 7 || key[0] != '#' || !it.value().is_number() || !(it.value().get<double>() > 0.))
                    continue;
                merged[filament_library_normalize_color(key)] = it.value().get<double>();
            }
        } catch (const std::exception &e) {
            BOOST_LOG_TRIVIAL(warning) << "My filaments: ignoring a TD map that does not parse: " << e.what();
        }
    };
    merge_from(current);                                                   // what the project had
    merge_from(filament_library_td_map_json(load_filament_library()));    // the library wins
    const std::string value = merged.empty() ? std::string() : merged.dump();
    if (value == current)
        return false;
    bundle->project_config.set_key_value("filament_transmission_distances", new ConfigOptionString(value));
    return true;
}

float filament_library_slot_td(unsigned int physical_filament_id)
{
    PresetBundle *bundle = wxGetApp().preset_bundle;
    if (bundle == nullptr || physical_filament_id == 0 || !bundle->project_config.has("filament_transmission_distances"))
        return 0.f;
    const std::vector<std::string> colours = project_slot_colours();
    if (physical_filament_id > colours.size())
        return 0.f;
    const std::vector<float> tds =
        filament_tds_for_colours(bundle->project_config.opt_string("filament_transmission_distances"), colours);
    return tds[physical_filament_id - 1];
}

// ---- Dialog -------------------------------------------------------------------------------------------------------

FilamentLibraryDialog::FilamentLibraryDialog(wxWindow *parent)
    : wxDialog(parent, wxID_ANY, _L("My filaments"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER)
{
    m_entries = load_filament_library();
    const int gap = FromDIP(8);

    auto *root = new wxBoxSizer(wxVERTICAL);
    auto *intro = new wxStaticText(this, wxID_ANY,
                                   _L("Your filaments with their colour and TD. A slot whose colour matches one of these uses its "
                                      "TD in texture zones, unless the zone sets its own. Untick In stock for spools you don't have."));
    intro->Wrap(FromDIP(440)); // wrapped, so the text doesn't set a wide minimum width for the window
    root->Add(intro, 0, wxEXPAND | wxALL, gap);

    m_list = new wxDataViewListCtrl(this, wxID_ANY, wxDefaultPosition, wxSize(FromDIP(460), FromDIP(260)));
    m_list->SetMinSize(wxSize(FromDIP(300), FromDIP(110))); // the window may be shrunk below the starting size
    m_list->AppendToggleColumn(_L("In stock"), wxDATAVIEW_CELL_ACTIVATABLE, FromDIP(70));
    m_list->AppendIconTextColumn(_L("Filament"), wxDATAVIEW_CELL_INERT, FromDIP(260));
    m_list->AppendTextColumn(_L("TD (mm)"), wxDATAVIEW_CELL_INERT, FromDIP(80));
    m_list->Bind(wxEVT_DATAVIEW_ITEM_VALUE_CHANGED, &FilamentLibraryDialog::on_value_changed, this);
    m_list->Bind(wxEVT_DATAVIEW_ITEM_ACTIVATED, [this](wxDataViewEvent &) { on_edit(); });
    root->Add(m_list, 1, wxEXPAND | wxLEFT | wxRIGHT, gap);

    auto *edit_row = new wxBoxSizer(wxHORIZONTAL);
    auto  add_button = [this, edit_row, gap](const wxString &label, void (FilamentLibraryDialog::*handler)()) {
        auto *btn = new wxButton(this, wxID_ANY, label);
        btn->Bind(wxEVT_BUTTON, [this, handler](wxCommandEvent &) { (this->*handler)(); });
        edit_row->Add(btn, 0, wxRIGHT, gap / 2);
    };
    add_button(_L("Add"), &FilamentLibraryDialog::on_add);
    add_button(_L("Edit"), &FilamentLibraryDialog::on_edit);
    add_button(_L("Delete"), &FilamentLibraryDialog::on_delete);
    add_button(_L("Add slot colours"), &FilamentLibraryDialog::on_add_from_slots);
    root->Add(edit_row, 0, wxEXPAND | wxALL, gap);

    auto *use_row = new wxBoxSizer(wxHORIZONTAL);
    use_row->Add(new wxStaticText(this, wxID_ANY, _L("Put the selected filament in:")), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    m_slot_sizer = new wxBoxSizer(wxHORIZONTAL);
    use_row->Add(m_slot_sizer, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    use_row->AddStretchSpacer();
    auto *suggest_btn = new wxButton(this, wxID_ANY, _L("Suggest best set..."));
    suggest_btn->SetToolTip(_L("Looks at the model's texture colours and ranks which of your in-stock filaments, one per slot, "
                               "can mix closest to them."));
    suggest_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { on_suggest(); });
    use_row->Add(suggest_btn, 0, wxALIGN_CENTER_VERTICAL);
    root->Add(use_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, gap);

    root->Add(CreateStdDialogButtonSizer(wxCLOSE), 0, wxEXPAND | wxALL, gap);
    Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { EndModal(wxID_CLOSE); }, wxID_CLOSE);

    rebuild_list();
    wxGetApp().UpdateDlgDarkUI(this);
    rebuild_slot_buttons(); // after the dark theme, so the nozzles are drawn on the final background
    SetSizerAndFit(root);
    SetSize(wxSize(FromDIP(520), -1)); // start compact; the window can still be resized larger
    CenterOnParent();
}

void FilamentLibraryDialog::rebuild_list()
{
    m_updating = true;
    m_list->DeleteAllItems();
    const int swatch = FromDIP(14);
    for (const FilamentLibraryEntry &entry : m_entries) {
        wxVector<wxVariant> row;
        row.push_back(wxVariant(entry.in_stock));
        wxIcon icon;
        icon.CopyFromBitmap(swatch_bitmap(entry.color, swatch));
        const wxString label = entry.name.empty() ? wxString::FromUTF8(entry.color) :
                                                    wxString::FromUTF8(entry.name) + "  (" + wxString::FromUTF8(entry.color) + ")";
        wxVariant icon_text;
        icon_text << wxDataViewIconText(label, icon);
        row.push_back(icon_text);
        row.push_back(wxVariant(entry.td_mm > 0.f ? wxString::Format("%.2f", entry.td_mm) : wxString("-")));
        m_list->AppendItem(row);
    }
    m_updating = false;
}

void FilamentLibraryDialog::rebuild_slot_buttons()
{
    const std::vector<std::string> colours = project_slot_colours();
    if (m_slot_buttons.size() != colours.size()) {
        m_slot_sizer->Clear(true);
        m_slot_buttons.clear();
        for (size_t i = 0; i < colours.size(); ++i) {
            auto *btn = new wxBitmapButton(this, wxID_ANY, wxBitmap(), wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxBU_EXACTFIT);
            btn->Bind(wxEVT_BUTTON, [this, i](wxCommandEvent &) { on_use_in_slot(i); });
            m_slot_sizer->Add(btn, 0, wxRIGHT, FromDIP(4));
            m_slot_buttons.push_back(btn);
        }
    }
    for (size_t i = 0; i < m_slot_buttons.size(); ++i) {
        // TRN %d is the tool number on the printer, counted from 0 (T0, T1, ...).
        const wxString tool = wxString::Format(_L("T%d"), int(i));
        m_slot_buttons[i]->SetBitmap(nozzle_bitmap(this, colours[i], tool));
        m_slot_buttons[i]->SetToolTip(wxString::Format(_L("Put the selected filament in %s (now %s)"), tool, wxString::FromUTF8(colours[i])));
    }
    Layout();
}

int FilamentLibraryDialog::selected_row() const
{
    const wxDataViewItem item = m_list->GetSelection();
    return item.IsOk() ? m_list->ItemToRow(item) : -1;
}

void FilamentLibraryDialog::persist()
{
    if (!save_filament_library(m_entries))
        BOOST_LOG_TRIVIAL(warning) << "My filaments: could not save the library preset, kept the local copy only";
    if (sync_filament_library_to_project())
        if (Plater *plater = wxGetApp().plater())
            plater->sidebar().update_texture_mapping_panel();
}

bool FilamentLibraryDialog::edit_entry(FilamentLibraryEntry &entry, const wxString &title)
{
    wxDialog dlg(this, wxID_ANY, title);
    const int gap   = FromDIP(8);
    auto     *grid  = new wxFlexGridSizer(2, gap, gap);
    grid->AddGrowableCol(1);
    grid->Add(new wxStaticText(&dlg, wxID_ANY, _L("Name")), 0, wxALIGN_CENTER_VERTICAL);
    auto *name = new wxTextCtrl(&dlg, wxID_ANY, wxString::FromUTF8(entry.name), wxDefaultPosition, wxSize(FromDIP(220), -1));
    grid->Add(name, 1, wxEXPAND);
    grid->Add(new wxStaticText(&dlg, wxID_ANY, _L("Colour")), 0, wxALIGN_CENTER_VERTICAL);
    auto *colour = new wxColourPickerCtrl(&dlg, wxID_ANY, wxColour(entry.color));
    grid->Add(colour, 0);
    grid->Add(new wxStaticText(&dlg, wxID_ANY, _L("TD (mm)")), 0, wxALIGN_CENTER_VERTICAL);
    auto *td = new wxSpinCtrlDouble(&dlg, wxID_ANY, wxEmptyString, wxDefaultPosition, wxSize(FromDIP(100), -1),
                                    wxSP_ARROW_KEYS, 0.0, 50.0, entry.td_mm, 0.05);
    td->SetDigits(2);
    td->SetToolTip(_L("0 = not measured yet."));
    grid->Add(td, 0);
    grid->Add(new wxStaticText(&dlg, wxID_ANY, wxEmptyString));
    auto *stock = new wxCheckBox(&dlg, wxID_ANY, _L("In stock"));
    stock->SetValue(entry.in_stock);
    grid->Add(stock, 0);
    auto *root = new wxBoxSizer(wxVERTICAL);
    root->Add(grid, 1, wxEXPAND | wxALL, gap);
    root->Add(dlg.CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, gap);
    dlg.SetSizerAndFit(root);
    wxGetApp().UpdateDlgDarkUI(&dlg);
    dlg.CenterOnParent();
    if (dlg.ShowModal() != wxID_OK)
        return false;
    entry.name     = name->GetValue().ToUTF8().data();
    entry.color    = filament_library_normalize_color(colour->GetColour().GetAsString(wxC2S_HTML_SYNTAX).ToStdString());
    entry.td_mm    = float(td->GetValue());
    entry.in_stock = stock->GetValue();
    return true;
}

void FilamentLibraryDialog::on_add()
{
    FilamentLibraryEntry entry;
    const std::vector<std::string> colours = project_slot_colours();
    if (m_last_slot < colours.size())
        entry.color = filament_library_normalize_color(colours[m_last_slot]);
    if (!edit_entry(entry, _L("Add filament")))
        return;
    m_entries.push_back(entry);
    persist();
    rebuild_list();
}

void FilamentLibraryDialog::on_edit()
{
    const int row = selected_row();
    if (row < 0 || size_t(row) >= m_entries.size())
        return;
    FilamentLibraryEntry entry = m_entries[size_t(row)];
    if (!edit_entry(entry, _L("Edit filament")))
        return;
    m_entries[size_t(row)] = entry;
    persist();
    rebuild_list();
}

void FilamentLibraryDialog::on_delete()
{
    const int row = selected_row();
    if (row < 0 || size_t(row) >= m_entries.size())
        return;
    m_entries.erase(m_entries.begin() + row);
    persist();
    rebuild_list();
}

void FilamentLibraryDialog::on_add_from_slots()
{
    const std::vector<std::string> colours = project_slot_colours();
    size_t added = 0;
    for (const std::string &raw : colours) {
        const std::string hex = filament_library_normalize_color(raw);
        if (std::any_of(m_entries.begin(), m_entries.end(), [&hex](const FilamentLibraryEntry &e) { return e.color == hex; }))
            continue;
        FilamentLibraryEntry entry;
        entry.color = hex;
        entry.td_mm = 0.f;
        m_entries.push_back(entry);
        ++added;
    }
    if (added == 0) {
        wxMessageBox(_L("Every slot colour is already in the list."), _L("My filaments"), wxOK | wxICON_INFORMATION, this);
        return;
    }
    persist();
    rebuild_list();
}

void FilamentLibraryDialog::on_use_in_slot(size_t slot)
{
    const int row = selected_row();
    if (row < 0 || size_t(row) >= m_entries.size()) {
        wxMessageBox(_L("Select a filament in the list first, then click the nozzle to put it in."), _L("My filaments"),
                     wxOK | wxICON_INFORMATION, this);
        return;
    }
    m_last_slot = slot;
    apply_colour_to_slot(slot, m_entries[size_t(row)].color);
    refresh_sidebar_after_colour_change();
    rebuild_slot_buttons();
}

void FilamentLibraryDialog::on_value_changed(wxDataViewEvent &evt)
{
    if (m_updating)
        return;
    const int row = m_list->ItemToRow(evt.GetItem());
    if (row < 0 || size_t(row) >= m_entries.size() || evt.GetColumn() != 0)
        return;
    m_entries[size_t(row)].in_stock = m_list->GetToggleValue(unsigned(row), 0);
    persist();
}

void FilamentLibraryDialog::on_suggest()
{
    const std::vector<std::string> slot_colours = project_slot_colours();
    const size_t set_size = std::clamp<size_t>(slot_colours.size(), 1, 4);
    wxBusyCursor busy;
    const std::vector<Suggestion> results = suggest_sets(m_entries, set_size, 6);
    if (results.empty()) {
        wxMessageBox(_L("Nothing to suggest: the plate needs a model with texture colours, and the list needs at least two "
                        "filaments in stock."),
                     _L("Suggest best set"), wxOK | wxICON_INFORMATION, this);
        return;
    }

    wxDialog dlg(this, wxID_ANY, _L("Suggest best set"), wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    const int gap  = FromDIP(8);
    auto     *root = new wxBoxSizer(wxVERTICAL);
    root->Add(new wxStaticText(&dlg, wxID_ANY,
                               _L("Best sets of your in-stock filaments for this model's colours, best first. Error is the "
                                  "average colour difference the mixes can't reach (lower is better).")),
              0, wxEXPAND | wxALL, gap);
    auto *list = new wxDataViewListCtrl(&dlg, wxID_ANY, wxDefaultPosition, wxSize(FromDIP(520), FromDIP(200)));
    list->AppendTextColumn(_L("Error"), wxDATAVIEW_CELL_INERT, FromDIP(60));
    for (size_t i = 0; i < set_size; ++i)
        list->AppendIconTextColumn(wxString::Format(_L("T%d"), int(i)), wxDATAVIEW_CELL_INERT, FromDIP(115));
    const int swatch = FromDIP(14);

    // Keep a filament in the slot that already has its colour; fill the other slots in order.
    auto slot_order = [&slot_colours](const Suggestion &s, const std::vector<FilamentLibraryEntry> &lib) {
        std::vector<int> slot_of(s.entries.size(), -1);
        std::vector<bool> used(std::max<size_t>(slot_colours.size(), s.entries.size()), false);
        for (size_t k = 0; k < s.entries.size(); ++k)
            for (size_t slot = 0; slot < slot_colours.size(); ++slot)
                if (!used[slot] && filament_library_normalize_color(slot_colours[slot]) == lib[s.entries[k]].color) {
                    slot_of[k] = int(slot);
                    used[slot] = true;
                    break;
                }
        size_t next = 0;
        for (size_t k = 0; k < s.entries.size(); ++k)
            if (slot_of[k] < 0) {
                while (next < used.size() && used[next])
                    ++next;
                slot_of[k] = int(next);
                if (next < used.size())
                    used[next] = true;
            }
        std::vector<size_t> by_slot(s.entries.size(), size_t(-1));
        for (size_t k = 0; k < s.entries.size(); ++k)
            if (size_t(slot_of[k]) < by_slot.size())
                by_slot[size_t(slot_of[k])] = s.entries[k];
        return by_slot;
    };

    std::vector<std::vector<size_t>> ordered;
    for (const Suggestion &s : results) {
        ordered.push_back(slot_order(s, m_entries));
        wxVector<wxVariant> row;
        row.push_back(wxVariant(wxString::Format("%.1f", s.error * 100.)));
        for (size_t idx : ordered.back()) {
            wxVariant cell;
            if (idx < m_entries.size()) {
                wxIcon icon;
                icon.CopyFromBitmap(swatch_bitmap(m_entries[idx].color, swatch));
                cell << wxDataViewIconText(wxString::FromUTF8(m_entries[idx].name.empty() ? m_entries[idx].color : m_entries[idx].name), icon);
            } else
                cell << wxDataViewIconText(wxString("-"));
            row.push_back(cell);
        }
        list->AppendItem(row);
    }
    list->SelectRow(0);
    root->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, gap);
    auto *buttons = new wxStdDialogButtonSizer();
    auto *apply   = new wxButton(&dlg, wxID_OK, _L("Apply to slots"));
    buttons->AddButton(apply);
    buttons->AddButton(new wxButton(&dlg, wxID_CANCEL));
    buttons->Realize();
    root->Add(buttons, 0, wxEXPAND | wxALL, gap);
    dlg.SetSizerAndFit(root);
    wxGetApp().UpdateDlgDarkUI(&dlg);
    dlg.CenterOnParent();
    if (dlg.ShowModal() != wxID_OK)
        return;
    const wxDataViewItem item = list->GetSelection();
    const int row = item.IsOk() ? list->ItemToRow(item) : 0;
    if (row < 0 || size_t(row) >= ordered.size())
        return;
    for (size_t slot = 0; slot < ordered[size_t(row)].size(); ++slot)
        if (ordered[size_t(row)][slot] < m_entries.size() && slot < slot_colours.size() &&
            filament_library_normalize_color(slot_colours[slot]) != m_entries[ordered[size_t(row)][slot]].color)
            apply_colour_to_slot(slot, m_entries[ordered[size_t(row)][slot]].color);
    refresh_sidebar_after_colour_change();
    rebuild_slot_buttons();
}

} // namespace GUI
} // namespace Slic3r
