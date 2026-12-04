// Runs inside Control's Coherent view. All visible controls are OptionsTab's own
// components; this file adds data and translations, with the game's fonts and controls.
(function () {
    "use strict";
    var cfg = window.__controlFGConfig;
    var labels = Object.create(null), rows = null, mobx = null;
    // Native slider labels need explicit vertical alignment; retain native typography.
    var sliderValueStyle = {display: "flex", alignItems: "center", justifyContent: "center", padding: 0};
    function label(key, text) { labels[key] = text; return key; }
    function choice(key, value, text) {
        return {m_value: value, m_strLabelLocID: label(key + "_V" + value, text)};
    }
    var schema = window.__controlFGSchema;
    var definitions = schema.options, protocol = schema.protocol;
    var nativeModel = null;
    var rowsByKey = Object.create(null), rowsById = Object.create(null);
    // R511: DirectStorage is a plain saved toggle that applies at the next
    // launch. No confirm dialog, no automatic restart.
    var storageStartup = null;
    function makeRows() {
        return definitions.map(function (definition, slot) {
            var key = "CFG_" + definition.localizationKey;
            label(key, definition.label);
            label(key + "_INFO", definition.description);
            var row = {
                m_iPropertyID: definition.id,
                m_eDataType: definition.presentation === "checkbox" ? 0 : definition.type === "choice" ? 3 : 1,
                m_strNameLocID: key,
                m_value: cfg.values[slot],
                m_defaultValue: cfg.defaults[slot],
                m_bIsDisabled: false,
                m_vecPossibleValues: [],
                m_minValue: definition.min || 0,
                m_maxValue: definition.max || 0,
                m_valueStep: definition.step || 1,
                cfgHeader: "",
                cfgDefinition: definition,
                cfgSlot: slot
            };
            if (definition.header) row.cfgHeader = label(key + "_HEADER", definition.header);
            row.m_vecPossibleValues = (definition.choices || []).filter(function (item) {
                return definition.capability !== "frameGeneration" || cfg.fgChoices.indexOf(item.value) !== -1;
            }).map(function (item) { return choice(key, item.value, item.label); });
            return row;
        }).filter(function (row) { return !row.cfgDefinition.hidden && (row.cfgDefinition.visibility !== "rtx40" || cfg.rtx40); });
    }
    function hiddenNative(row) {
        if (!row || row.cfgDefinition) return false;
        var rr = rowsByKey.RayReconstruction, gi = rowsByKey.GlobalIlluminationMode;
        if (!rr || !gi || rr.m_value !== 1 || gi.m_value !== 1) return false;
        var id = String(row.m_strNameLocID || ""), text = "";
        try { if (typeof window.__controlFGLoc === "function") text = String(window.__controlFGLoc(id) || ""); } catch (e) { text = ""; }
        var name = (id + " " + text).toLowerCase();
        return name.indexOf("sample") !== -1 && /ray|rt_/.test(name) &&
            !/diffuse|reflect|shadow|illumination|cfg_/.test(name);
    }
    function nativeOptionEnabled(name) {
        if (!nativeModel) return false;
        var groups = ["m_vecBoolProperties", "m_vecEnumProperties", "m_vecIntProperties"];
        return groups.some(function (group) {
            return Array.from(nativeModel[group] || []).some(function (property) {
                return property.m_strNameLocID === name && !property.m_bIsDisabled && Number(property.m_value) > 0;
            });
        });
    }
    function refresh() {
        // R512: on a copy of Control where DirectStorage cannot run, show it as
        // off (its real state) and say why, instead of a stuck, greyed tick.
        var storage = rowsByKey.DirectStorage;
        if (storage && !cfg.storageSupported) {
            storage.m_value = 0;
            label("CFG_STORAGE_INFO", "DirectStorage is not available on this copy of Control, so it is off. It needs the verified Steam build of the game.");
        }
        rows.forEach(function (row) {
            row.m_bIsDisabled = (row.cfgDefinition.key === "DirectStorage" && !cfg.storageSupported) || (row.cfgDefinition.requires || []).some(function (dependency) {
                var source = rowsByKey[dependency.key];
                return !source || source.m_value !== dependency.value;
            }) || (row.cfgDefinition.nativeRequires || []).some(function (name) { return !nativeOptionEnabled(name); });
        });
    }
    window.__controlFG = {
        // R516: the native Toggle only repaints when it receives new props. The
        // options page reads this during render, so MobX re-renders it when the
        // DirectStorage row changes, and the Toggle gets a fresh property object
        // (new checkmark and next-click value). Same id/key keeps focus.
        live: function (list) {
            return list.map(function (row) {
                if (!row || !row.cfgDefinition || row.cfgDefinition.key !== "DirectStorage") return row;
                var copy = Object.assign({}, row);
                copy.m_value = row.m_value; copy.m_bIsDisabled = row.m_bIsDisabled;
                return copy;
            });
        },
        rows: function (require, model) {
            nativeModel = model || null;
            if (rows) { mobx.runInAction(refresh); return rows; }
            mobx = require("./node_modules/mobx/lib/mobx.module.js");
            rows = mobx.observable.array(makeRows());
            rows.forEach(function (row) {
                rowsByKey[row.cfgDefinition.key] = row;
                rowsById[row.m_iPropertyID] = row;
            });
            var map = require("./northlight/LinkComponents/OptionsTab/OptionToDescriptionModeMap.ts");
            rows.forEach(function (r) {
                map.default[r.m_strNameLocID] = 2; // Native text-only description panel.
                map.NO_WARNING_WHEN_DISABLED[r.m_strNameLocID] = true;
            });
            var engine = require("northlight/vendor/coherent"), original = engine.trigger;
            var storageRow = rowsByKey.DirectStorage, storageInfo = storageRow ? labels.CFG_STORAGE_INFO : "";
            if (storageRow) storageStartup = storageRow.m_value;
            engine.on("CFG_STORAGE_SAVED", function () {
                if (!storageRow) return;
                label("CFG_STORAGE_INFO", storageRow.m_value === storageStartup ? storageInfo :
                    "Saved. DirectStorage will be " + (storageRow.m_value ? "on" : "off") + " the next time you start Control.");
                mobx.runInAction(refresh);
            });
            engine.on("CFG_STORAGE_FAILED", function () {
                label("CFG_STORAGE_INFO", "Could not save the DirectStorage setting. It remains unchanged.");
                mobx.runInAction(refresh);
            });
            var pending = Object.create(null), confirmed = Object.create(null);
            rows.forEach(function (r) {
                var id = r.m_iPropertyID;
                pending[id] = []; confirmed[id] = r.m_value;
                [false, true].forEach(function (success) {
                    engine.on("CFG_" + (success ? "OK_" : "FAIL_") + id, function () {
                        if (!pending[id].length) return;
                        var requested = pending[id].shift();
                        if (success) confirmed[id] = requested;
                        mobx.runInAction(function () {
                            if (!pending[id].length) r.m_value = confirmed[id];
                            refresh();
                        });
                    });
                });
            });
            // The persistent resource contains a startup snapshot. A fresh view
            // must read live native settings before treating that snapshot as current.
            var incomingChoices = null, incomingDefaults = null;
            engine.on("CFG_CHOICES_BEGIN", function () { incomingChoices = []; });
            var fgRow = rowsByKey.FrameGeneration;
            fgRow.cfgDefinition.choices.forEach(function (item) {
                engine.on("CFG_CHOICE_FG_" + item.value, function () {
                    if (incomingChoices) incomingChoices.push(item.value);
                });
            });
            engine.on("CFG_CHOICES_END", function () {
                if (!incomingChoices) return;
                cfg.fgChoices = incomingChoices;
                mobx.runInAction(function () {
                    fgRow.m_vecPossibleValues = fgRow.cfgDefinition.choices.filter(function (item) {
                        return incomingChoices.indexOf(item.value) !== -1;
                    }).map(function (item) { return choice(fgRow.m_strNameLocID, item.value, item.label); });
                });
                incomingChoices = null;
            });
            engine.on("CFG_DEFAULT_BEGIN", function () { incomingDefaults = definitions.map(function () { return 0; }); });
            definitions.forEach(function (_, slot) {
                for (var bit = 0; bit < protocol.stateBits; ++bit) (function (b) {
                    engine.on("CFG_DEFAULT_" + slot + "_" + b, function () {
                        if (incomingDefaults) incomingDefaults[slot] |= (1 << b);
                    });
                }(bit));
            });
            engine.on("CFG_DEFAULT_END", function () {
                if (!incomingDefaults) return;
                cfg.defaults = incomingDefaults;
                mobx.runInAction(function () {
                    rows.forEach(function (row) { row.m_defaultValue = cfg.defaults[row.cfgSlot]; });
                });
                incomingDefaults = null;
            });
            var incoming = null;
            engine.on("CFG_STATE_BEGIN", function () { incoming = definitions.map(function () { return 0; }); });
            definitions.forEach(function (_, index) {
                for (var bit = 0; bit < protocol.stateBits; ++bit) (function (b) {
                    engine.on("CFG_STATE_" + index + "_" + b, function () {
                        if (incoming) incoming[index] |= (1 << b);
                    });
                }(bit));
            });
            engine.on("CFG_STATE_END", function () {
                if (!incoming) return;
                mobx.runInAction(function () {
                    rows.forEach(function (r) {
                        var id = r.m_iPropertyID;
                        confirmed[id] = incoming[r.cfgSlot];
                        if (!pending[id].length) r.m_value = confirmed[id];
                    });
                    refresh();
                });
                incoming = null;
            });
            engine.trigger = function (event, id, value) {
                if ((event === "OnEnumGraphicsPropertySet" || event === "OnIntGraphicsPropertySet" || event === "OnBoolGraphicsPropertySet") && id >= protocol.firstId && id < protocol.endId) {
                    var row = rowsById[id];
                    if (row && row.cfgDefinition.presentation === "checkbox" && typeof value === "boolean") value = Number(value);
                    if (!row || row.m_bIsDisabled || !Number.isInteger(value)) return;
                    if (row.cfgDefinition.presentation === "slider") {
                        var selected = row.cfgDefinition.choices[value];
                        if (!selected) return;
                        value = selected.value;
                    }
                    if (row.cfgDefinition.type === "choice" ? !row.m_vecPossibleValues.some(function (v) { return v.m_value === value; }) : value < row.m_minValue || value > row.m_maxValue || (value - row.m_minValue) % row.m_valueStep !== 0) return;
                    pending[id].push(value);
                    mobx.runInAction(function () { row.m_value = value; refresh(); });
                } else if (event === "OnGraphicsReset") {
                    mobx.runInAction(function () {
                        rows.forEach(function (r) {
                            if (r.cfgDefinition.restartRequired) return;
                            r.m_value = cfg.defaults[r.cfgSlot];
                            pending[r.m_iPropertyID].push(r.m_value);
                        });
                        refresh();
                    });
                }
                if (rowsById[id] && (event === "OnEnumGraphicsPropertySet" || event === "OnIntGraphicsPropertySet" || event === "OnBoolGraphicsPropertySet"))
                    return original.call(engine, event === "OnBoolGraphicsPropertySet" ? "OnEnumGraphicsPropertySet" : event, id, value);
                return original.apply(engine, arguments);
            };
            mobx.runInAction(refresh);
            original.call(engine, "OnEnumGraphicsPropertySet", protocol.handshakeId, protocol.version);
            return rows;
        },
        order: function (allRows) {
            // R569: with RR on and Global Illumination set to New, the mod sets
            // its own GI ray count, so the game's Ray Tracing Samples Count row
            // is hidden (its saved value is kept and returns with Legacy).
            allRows = allRows.filter(function (row) { return !hiddenNative(row); });
            var nativeRows = allRows.filter(function (row) { return !row.cfgDefinition; });
            var customRows = allRows.filter(function (row) { return !!row.cfgDefinition; });
            var result = [], inserted = Object.create(null);
            nativeRows.forEach(function (row, index) {
                result.push(row);
                customRows.forEach(function (custom) {
                    if (custom.cfgDefinition.afterNative === row.m_strNameLocID) { result.push(custom); inserted[custom.m_iPropertyID] = true; }
                });
                Object.keys(schema.layout.groups).forEach(function (group) {
                    var anchor = nativeRows.findIndex(function (item) {
                        return item.m_strNameLocID === schema.layout.groups[group];
                    });
                    var next = nativeRows[index + 1];
                    var boundary = !next || schema.layout.boundaries.indexOf(next.m_strNameLocID) !== -1;
                    if (anchor >= 0 && index >= anchor && boundary && !inserted[group]) {
                        customRows.forEach(function (custom) { if (custom.cfgDefinition.group === group && !inserted[custom.m_iPropertyID]) { result.push(custom); inserted[custom.m_iPropertyID] = true; } });
                        inserted[group] = true;
                    }
                });
            });
            // Keep controls usable if a native group is absent; never discard rows.
            customRows.forEach(function (row) { if (!inserted[row.m_iPropertyID]) result.push(row); });
            return result;
        },
        confirmProps: function (row) {
            return {}; // R511: no mod row uses the native confirm dialog.
        },
        slider: function (row) {
            var values = row.cfgDefinition.choices;
            var index = values.findIndex(function (item) { return item.value === row.m_value; });
            return Object.assign({}, row, {m_eDataType: 1, m_value: row.m_bIsDisabled ? 0 : Math.max(0, index),
                m_minValue: 0, m_maxValue: values.length - 1, m_valueStep: 1});
        },
        sliderValueStyle: function (row) {
            return row && row.cfgDefinition ? sliderValueStyle : undefined;
        },
        sliderLabels: function (row) {
            return row.cfgDefinition && row.cfgDefinition.presentation === "slider" ?
                row.cfgDefinition.choices.map(function (item) { return item.label; }) : [];
        },
        suffix: function (key) {
            var definition = definitions.find(function (option) { return "CFG_" + option.localizationKey === key; });
            return definition && definition.suffix || "";
        },
        translate: function (key) {
            // Unknown CFG descriptions are intentionally blank, never hotpink.
            return Object.prototype.hasOwnProperty.call(labels, key) ? labels[key] : "";
        }
    };
}());
