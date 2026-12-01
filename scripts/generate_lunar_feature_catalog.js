#!/usr/bin/env node

// Convert the official USGS/IAU lunar nomenclature shapefiles into the
// compact, offline JSON catalogue embedded by PlanetCapture.  No npm modules
// are required; this deliberately keeps release regeneration reproducible on
// an observatory PC with only the bundled Node runtime available.

const fs = require("fs");
const path = require("path");

function parseArguments(argv) {
    const values = new Map();
    for (let index = 2; index < argv.length; index += 2) {
        const key = argv[index];
        const value = argv[index + 1];
        if (!key.startsWith("--") || value === undefined) {
            throw new Error("Expected --name value arguments");
        }
        values.set(key.slice(2), value);
    }
    for (const required of ["centres", "polygons", "lines", "output"]) {
        if (!values.has(required)) throw new Error(`Missing --${required}`);
    }
    return Object.fromEntries(values);
}

function readDbf(fileName) {
    const data = fs.readFileSync(fileName);
    const recordCount = data.readUInt32LE(4);
    const headerLength = data.readUInt16LE(8);
    const recordLength = data.readUInt16LE(10);
    const fields = [];
    for (let offset = 32; data[offset] !== 0x0d; offset += 32) {
        const descriptor = data.subarray(offset, offset + 32);
        const terminator = descriptor.indexOf(0);
        fields.push({
            name: descriptor.subarray(0, terminator < 0 ? 11 : terminator)
                .toString("ascii"),
            type: String.fromCharCode(descriptor[11]),
            length: descriptor[16]
        });
    }
    const records = [];
    for (let index = 0; index < recordCount; ++index) {
        const record = data.subarray(
            headerLength + index * recordLength,
            headerLength + (index + 1) * recordLength);
        if (record[0] === 0x2a) continue;
        let fieldOffset = 1;
        const decoded = {};
        for (const field of fields) {
            const text = record.subarray(fieldOffset, fieldOffset + field.length)
                .toString("utf8").trim();
            decoded[field.name] = field.type === "N"
                ? (text.length === 0 ? 0 : Number(text))
                : text;
            fieldOffset += field.length;
        }
        records.push(decoded);
    }
    return records;
}

function readShapeParts(fileName) {
    const data = fs.readFileSync(fileName);
    const records = [];
    for (let offset = 100; offset + 8 <= data.length;) {
        const contentBytes = data.readInt32BE(offset + 4) * 2;
        const start = offset + 8;
        const end = start + contentBytes;
        if (end > data.length) throw new Error(`Truncated SHP record in ${fileName}`);
        const shapeType = data.readInt32LE(start);
        const parts = [];
        if (shapeType === 3 || shapeType === 5) {
            const partCount = data.readInt32LE(start + 36);
            const pointCount = data.readInt32LE(start + 40);
            const partStarts = [];
            for (let part = 0; part < partCount; ++part)
                partStarts.push(data.readInt32LE(start + 44 + part * 4));
            const pointsOffset = start + 44 + partCount * 4;
            for (let part = 0; part < partCount; ++part) {
                const first = partStarts[part];
                const last = part + 1 < partCount ? partStarts[part + 1] : pointCount;
                const points = [];
                for (let point = first; point < last; ++point) {
                    const pointOffset = pointsOffset + point * 16;
                    points.push([
                        data.readDoubleLE(pointOffset),
                        data.readDoubleLE(pointOffset + 8)
                    ]);
                }
                if (points.length > 1) parts.push(points);
            }
        }
        records.push(parts);
        offset = end;
    }
    return records;
}

function normalizeLongitude(value) {
    let normalized = ((value + 180) % 360 + 360) % 360 - 180;
    if (normalized === -180 && value > 0) normalized = 180;
    return normalized;
}

function rounded(value, decimals = 5) {
    const scale = 10 ** decimals;
    return Math.round(value * scale) / scale;
}

function pointSegmentDistanceSquared(point, start, end) {
    const dx = end[0] - start[0];
    const dy = end[1] - start[1];
    if (dx === 0 && dy === 0) {
        const px = point[0] - start[0];
        const py = point[1] - start[1];
        return px * px + py * py;
    }
    const t = Math.max(0, Math.min(1,
        ((point[0] - start[0]) * dx + (point[1] - start[1]) * dy) /
        (dx * dx + dy * dy)));
    const px = point[0] - (start[0] + t * dx);
    const py = point[1] - (start[1] + t * dy);
    return px * px + py * py;
}

function simplifyOpen(points, tolerance) {
    if (points.length <= 2) return points;
    const keep = new Uint8Array(points.length);
    keep[0] = 1;
    keep[points.length - 1] = 1;
    const stack = [[0, points.length - 1]];
    const toleranceSquared = tolerance * tolerance;
    while (stack.length > 0) {
        const [first, last] = stack.pop();
        let furthest = -1;
        let furthestDistance = toleranceSquared;
        for (let index = first + 1; index < last; ++index) {
            const distance = pointSegmentDistanceSquared(
                points[index], points[first], points[last]);
            if (distance > furthestDistance) {
                furthestDistance = distance;
                furthest = index;
            }
        }
        if (furthest >= 0) {
            keep[furthest] = 1;
            stack.push([first, furthest], [furthest, last]);
        }
    }
    return points.filter((_, index) => keep[index] !== 0);
}

function compactPart(points, diameterKilometres, closed) {
    if (points.length < 2) return [];
    let unwrapped = [];
    let previousLongitude = normalizeLongitude(points[0][0]);
    unwrapped.push([previousLongitude, points[0][1]]);
    for (let index = 1; index < points.length; ++index) {
        let longitude = normalizeLongitude(points[index][0]);
        while (longitude - previousLongitude > 180) longitude -= 360;
        while (longitude - previousLongitude < -180) longitude += 360;
        unwrapped.push([longitude, points[index][1]]);
        previousLongitude = longitude;
    }
    const wasClosed = closed && unwrapped.length > 2;
    if (wasClosed) {
        const last = unwrapped[unwrapped.length - 1];
        const first = unwrapped[0];
        if (Math.hypot(last[0] - first[0], last[1] - first[1]) < 1e-8)
            unwrapped.pop();
        // A closed ring has identical endpoints, which defeats ordinary
        // Douglas-Peucker.  Split it at the point furthest from the first.
        let split = 1;
        let distance = 0;
        for (let index = 1; index < unwrapped.length; ++index) {
            const dx = unwrapped[index][0] - unwrapped[0][0];
            const dy = unwrapped[index][1] - unwrapped[0][1];
            if (dx * dx + dy * dy > distance) {
                distance = dx * dx + dy * dy;
                split = index;
            }
        }
        unwrapped = simplifyOpen(unwrapped.slice(0, split + 1),
                                 Math.max(0.002, Math.min(0.08,
                                     diameterKilometres * 0.00035)))
            .concat(simplifyOpen(unwrapped.slice(split),
                                 Math.max(0.002, Math.min(0.08,
                                     diameterKilometres * 0.00035))).slice(1));
    } else {
        unwrapped = simplifyOpen(unwrapped,
            Math.max(0.002, Math.min(0.08, diameterKilometres * 0.00035)));
    }
    const maximumPoints = 180;
    if (unwrapped.length > maximumPoints) {
        const reduced = [];
        const denominator = wasClosed ? maximumPoints : maximumPoints - 1;
        for (let index = 0; index < maximumPoints; ++index) {
            const source = Math.min(unwrapped.length - 1,
                Math.round(index * (unwrapped.length - (wasClosed ? 0 : 1)) /
                           denominator));
            reduced.push(unwrapped[source]);
        }
        unwrapped = reduced;
    }
    const result = unwrapped.map(([longitude, latitude]) => [
        rounded(normalizeLongitude(longitude)), rounded(latitude)
    ]);
    if (wasClosed && result.length > 2) result.push(result[0]);
    return result;
}

const chineseNames = new Map(Object.entries({
    "Oceanus Procellarum": "风暴洋", "Mare Imbrium": "雨海",
    "Mare Tranquillitatis": "静海", "Mare Nubium": "云海",
    "Mare Serenitatis": "澄海", "Mare Fecunditatis": "丰富海",
    "Mare Humorum": "湿海", "Mare Crisium": "危海",
    "Mare Nectaris": "酒海", "Mare Frigoris": "冷海",
    "Mare Vaporum": "汽海", "Mare Insularum": "岛海",
    "Mare Australe": "南海", "Mare Orientale": "东方海",
    "Mare Smythii": "史密斯海", "Mare Marginis": "界海",
    "Mare Moscoviense": "莫斯科海", "Mare Ingenii": "智海",
    "Mare Humboldtianum": "洪堡海", "Sinus Iridum": "虹湾",
    "Tycho": "第谷", "Copernicus": "哥白尼", "Plato": "柏拉图",
    "Kepler": "开普勒", "Aristarchus": "阿里斯塔克斯",
    "Clavius": "克拉维斯", "Grimaldi": "格里马尔迪",
    "Langrenus": "朗格伦努斯", "Petavius": "佩塔维斯",
    "Gassendi": "伽桑狄", "Alphonsus": "阿尔丰斯",
    "Ptolemaeus": "托勒密", "Archimedes": "阿基米德",
    "Eratosthenes": "埃拉托色尼", "Bi Sheng": "毕昇",
    "Schickard": "施卡德", "Nansen": "南森",
    "Montes Apenninus": "亚平宁山脉", "Montes Caucasus": "高加索山脉",
    "Montes Alpes": "阿尔卑斯山脉", "Rupes Recta": "直壁"
}));

function geometryMap(dbfFile, shpFile, closed) {
    const rows = readDbf(dbfFile);
    const shapes = readShapeParts(shpFile);
    if (rows.length !== shapes.length)
        throw new Error(`DBF/SHP count mismatch for ${dbfFile}`);
    const result = new Map();
    rows.forEach((row, index) => {
        const parts = shapes[index]
            .sort((left, right) => right.length - left.length)
            .slice(0, 4)
            .map(points => compactPart(points, row.diameter || 0, closed))
            .filter(points => points.length > 1);
        if (parts.length > 0) result.set(row.link || row.name, parts);
    });
    return result;
}

function main() {
    const options = parseArguments(process.argv);
    const centreDbf = path.join(options.centres,
        "MOON_nomenclature_center_pts.dbf");
    const polygonDbf = path.join(options.polygons, "MOON_nomenclature_poly.dbf");
    const polygonShp = path.join(options.polygons, "MOON_nomenclature_poly.shp");
    const lineDbf = path.join(options.lines, "MOON_nomenclature_line.dbf");
    const lineShp = path.join(options.lines, "MOON_nomenclature_line.shp");
    const geometry = geometryMap(polygonDbf, polygonShp, true);
    for (const [key, parts] of geometryMap(lineDbf, lineShp, false))
        geometry.set(key, parts);

    const features = readDbf(centreDbf).map(row => {
        const record = {
            n: row.name,
            c: chineseNames.get(row.clean_name || row.name) || "",
            t: row.code,
            td: row.type,
            x: rounded(normalizeLongitude(row.center_lon)),
            y: rounded(row.center_lat),
            d: rounded(row.diameter, 3),
            o: row.origin,
            a: row.approval,
            ad: row.approvaldt ? row.approvaldt.slice(0, 10) : "",
            q: row.quad_name,
            u: row.link
        };
        const parts = geometry.get(row.link || row.name);
        if (parts && parts.length > 0) record.g = parts;
        return record;
    });
    features.sort((left, right) => right.d - left.d ||
        left.n.localeCompare(right.n, "en"));
    const output = {
        schema: 1,
        source: "USGS Astrogeology / IAU WGPSN Gazetteer of Planetary Nomenclature",
        coordinateSystem: "Moon 2000, planetocentric latitude, positive-east longitude",
        geometryNote: "Boundaries locate named features and are not exact geologic units.",
        featureCount: features.length,
        features
    };
    fs.mkdirSync(path.dirname(options.output), {recursive: true});
    fs.writeFileSync(options.output, JSON.stringify(output));
    console.log(`Wrote ${features.length} lunar features to ${options.output}`);
    console.log(`Features with official geometry: ${features.filter(x => x.g).length}`);
    console.log(`Size: ${fs.statSync(options.output).size} bytes`);
}

main();
