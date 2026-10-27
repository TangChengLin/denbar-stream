/**
 * @file tests/denbar/validate-report.mjs
 * @brief Validate real collector output with the repository's locked Ajv dependency.
 */
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import Ajv2020 from "ajv/dist/2020.js";

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "../..");
const schema = JSON.parse(fs.readFileSync(path.join(root, "docs/denbar/validation/result.schema.json"), "utf8"));
const validate = new Ajv2020({ allErrors: true, validateFormats: false }).compile(schema);
if (!process.argv[2]) throw new Error("Supply a real collector output JSON path.");
const report = JSON.parse(fs.readFileSync(process.argv[2], "utf8").replace(/^\uFEFF/, ""));
if (!validate(report)) throw new Error(JSON.stringify(validate.errors));
const bad = structuredClone(report);
bad.server.hardware.password = "must be rejected";
if (validate(bad)) throw new Error("Schema accepted an undeclared credential field.");
bad.server.hardware = report.server.hardware;
bad.qualification.status = "Verified";
if (validate(bad)) throw new Error("Observation schema promoted qualification.");
console.log("Report schema and credential/qualification rejection checks passed.");
