// normalize_queries rewrites TSBS's target-specific gob streams so all three
// servers execute the same generated hosts and half-open time ranges. TSBS's
// TimescaleDB generator keeps sub-second bounds; those bounds are canonical.
package main

import (
	"bufio"
	"encoding/gob"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"net/url"
	"os"
	"regexp"
	"sort"
	"strings"
	"time"
)

type HTTPQuery struct {
	HumanLabel       []byte
	HumanDescription []byte
	Method           []byte
	Path             []byte
	Body             []byte
	RawQuery         []byte
	StartTimestamp   int64
	EndTimestamp     int64
}

type TimescaleQuery struct {
	HumanLabel       []byte
	HumanDescription []byte
	Hypertable       []byte
	SqlQuery         []byte
}

type ManifestRow struct {
	Index            int      `json:"index"`
	HumanLabel       string   `json:"human_label"`
	HumanDescription string   `json:"human_description"`
	Hosts            []uint64 `json:"hosts"`
	Metric           string   `json:"metric"`
	StartNS          int64    `json:"start_ns"`
	EndNS            int64    `json:"end_ns"`
	WindowNS         int64    `json:"window_ns"`
	InfluxQuery      string   `json:"influx_query"`
	QuestDBQuery     string   `json:"questdb_query"`
	TimescaleQuery   string   `json:"timescaledb_query"`
}

var (
	hostPattern   = regexp.MustCompile(`host_([0-9]+)`)
	metricPattern = regexp.MustCompile(`(?i)max\s*\(\s*(usage_[a-z_]+)\s*\)`)
	startPattern  = regexp.MustCompile(`(?i)(?:time|timestamp)\s*>=\s*'([^']+)'`)
	endPattern    = regexp.MustCompile(`(?i)(?:time|timestamp)\s*<\s*'([^']+)'`)
)

type querySpec struct {
	hosts  []uint64
	metric string
	start  time.Time
	end    time.Time
}

func parseTime(raw string) (time.Time, error) {
	for _, format := range []string{
		time.RFC3339Nano,
		"2006-01-02 15:04:05.999999 -0700",
		"2006-01-02 15:04:05.999999999 -0700",
		"2006-01-02 15:04:05 -0700",
	} {
		if value, err := time.Parse(format, raw); err == nil {
			return value.UTC(), nil
		}
	}
	return time.Time{}, fmt.Errorf("unsupported TSBS time literal %q", raw)
}

func inspect(query string) (querySpec, error) {
	var spec querySpec
	seen := make(map[uint64]bool)
	for _, match := range hostPattern.FindAllStringSubmatch(query, -1) {
		var host uint64
		if _, err := fmt.Sscanf(match[1], "%d", &host); err != nil {
			return spec, err
		}
		if !seen[host] {
			spec.hosts = append(spec.hosts, host)
			seen[host] = true
		}
	}
	if len(spec.hosts) == 0 {
		return spec, errors.New("query contains no host_N filter")
	}
	metric := metricPattern.FindStringSubmatch(query)
	if len(metric) != 2 {
		return spec, errors.New("query is not a max(usage_*) aggregation")
	}
	spec.metric = metric[1]
	startMatch, endMatch := startPattern.FindStringSubmatch(query), endPattern.FindStringSubmatch(query)
	if len(startMatch) != 2 || len(endMatch) != 2 {
		return spec, errors.New("query is missing a half-open time range")
	}
	var err error
	if spec.start, err = parseTime(startMatch[1]); err != nil {
		return spec, err
	}
	if spec.end, err = parseTime(endMatch[1]); err != nil {
		return spec, err
	}
	if !spec.start.Before(spec.end) {
		return spec, errors.New("query has invalid time bounds")
	}
	return spec, nil
}

func readHTTP(path, format string) ([]HTTPQuery, error) {
	file, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer file.Close()
	decoder := gob.NewDecoder(file)
	var queries []HTTPQuery
	for {
		var query HTTPQuery
		if err := decoder.Decode(&query); err != nil {
			if err == io.EOF {
				return queries, nil
			}
			return nil, fmt.Errorf("decode %s query %d: %w", format, len(queries), err)
		}
		queries = append(queries, query)
	}
}

func readTimescale(path string) ([]TimescaleQuery, error) {
	file, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer file.Close()
	decoder := gob.NewDecoder(file)
	var queries []TimescaleQuery
	for {
		var query TimescaleQuery
		if err := decoder.Decode(&query); err != nil {
			if err == io.EOF {
				return queries, nil
			}
			return nil, fmt.Errorf("decode TimescaleDB query %d: %w", len(queries), err)
		}
		queries = append(queries, query)
	}
}

func writeHTTP(path, format string, queries []HTTPQuery) error {
	file, err := os.Create(path)
	if err != nil {
		return err
	}
	defer file.Close()
	encoder := gob.NewEncoder(file)
	for i := range queries {
		if err := encoder.Encode(&queries[i]); err != nil {
			return fmt.Errorf("encode %s query %d: %w", format, i, err)
		}
	}
	return nil
}

func writeTimescale(path string, queries []TimescaleQuery) error {
	file, err := os.Create(path)
	if err != nil {
		return err
	}
	defer file.Close()
	encoder := gob.NewEncoder(file)
	for i := range queries {
		if err := encoder.Encode(&queries[i]); err != nil {
			return fmt.Errorf("encode TimescaleDB query %d: %w", i, err)
		}
	}
	return nil
}

func rewriteBounds(query string, start, end time.Time, format string) (string, error) {
	startText, endText := start.UTC().Format(time.RFC3339Nano), end.UTC().Format(time.RFC3339Nano)
	if format == "timescaledb" {
		const timescaleFormat = "2006-01-02 15:04:05.999999 -0700"
		startText = start.UTC().Format(timescaleFormat)
		endText = end.UTC().Format(timescaleFormat)
	}
	if !startPattern.MatchString(query) || !endPattern.MatchString(query) {
		return "", errors.New("query has no replaceable timestamp bounds")
	}
	query = startPattern.ReplaceAllString(query, "time >= '"+startText+"'")
	if format == "questdb" {
		query = startPattern.ReplaceAllString(query, "timestamp >= '"+startText+"'")
	}
	query = endPattern.ReplaceAllString(query, "time < '"+endText+"'")
	if format == "questdb" {
		query = endPattern.ReplaceAllString(query, "timestamp < '"+endText+"'")
	}
	return query, nil
}

func setHTTPPath(query *HTTPQuery, format, sql string) error {
	parsed, err := url.Parse(string(query.Path))
	if err != nil {
		return err
	}
	values := parsed.Query()
	if format == "influx" {
		values.Set("q", sql)
	} else {
		values.Set("query", sql)
	}
	parsed.RawQuery = values.Encode()
	query.Path = []byte(parsed.String())
	query.RawQuery = []byte(sql)
	return nil
}

func setDescription(description []byte, start time.Time) []byte {
	text := string(description)
	separator := strings.LastIndex(text, ": ")
	if separator < 0 {
		return description
	}
	return []byte(text[:separator+2] + start.UTC().Format(time.RFC3339Nano))
}

func equalHosts(left, right []uint64) bool {
	a, b := append([]uint64(nil), left...), append([]uint64(nil), right...)
	sort.Slice(a, func(i, j int) bool { return a[i] < a[j] })
	sort.Slice(b, func(i, j int) bool { return b[i] < b[j] })
	if len(a) != len(b) {
		return false
	}
	for i := range a {
		if a[i] != b[i] {
			return false
		}
	}
	return true
}

func main() {
	canonicalPath := flag.String("timescaledb", "", "TSBS TimescaleDB gob query stream (canonical bounds)")
	influxPath := flag.String("influx", "", "TSBS Influx gob query stream")
	questPath := flag.String("questdb", "", "TSBS QuestDB gob query stream")
	outDir := flag.String("out-dir", "", "directory for normalized gob streams and manifest")
	flag.Parse()
	if *canonicalPath == "" || *influxPath == "" || *questPath == "" || *outDir == "" {
		fmt.Fprintln(os.Stderr, "usage: go run normalize_queries.go --timescaledb timescale.gob --influx influx.gob --questdb questdb.gob --out-dir DIR")
		os.Exit(2)
	}
	if err := os.MkdirAll(*outDir, 0755); err != nil {
		fatal(err)
	}
	influx, err := readHTTP(*influxPath, "InfluxDB")
	if err != nil {
		fatal(err)
	}
	quest, err := readHTTP(*questPath, "QuestDB")
	if err != nil {
		fatal(err)
	}
	timescale, err := readTimescale(*canonicalPath)
	if err != nil {
		fatal(err)
	}
	if len(influx) != len(quest) || len(quest) != len(timescale) {
		fatal(fmt.Errorf("query stream lengths differ: influx=%d questdb=%d timescaledb=%d", len(influx), len(quest), len(timescale)))
	}
	manifestPath := *outDir + "/manifest.jsonl"
	manifestFile, err := os.Create(manifestPath)
	if err != nil {
		fatal(err)
	}
	manifest := bufio.NewWriter(manifestFile)
	for i := range timescale {
		influxRaw, questRaw, timescaleRaw := string(influx[i].RawQuery), string(quest[i].RawQuery), string(timescale[i].SqlQuery)
		influxSpec, err := inspect(influxRaw)
		if err != nil {
			fatal(fmt.Errorf("influx query %d: %w", i, err))
		}
		questSpec, err := inspect(questRaw)
		if err != nil {
			fatal(fmt.Errorf("questdb query %d: %w", i, err))
		}
		timescaleSpec, err := inspect(timescaleRaw)
		if err != nil {
			fatal(fmt.Errorf("timescaledb query %d: %w", i, err))
		}
		if !equalHosts(influxSpec.hosts, questSpec.hosts) || !equalHosts(questSpec.hosts, timescaleSpec.hosts) ||
			strings.ToLower(influxSpec.metric) != strings.ToLower(questSpec.metric) || strings.ToLower(questSpec.metric) != strings.ToLower(timescaleSpec.metric) ||
			influxSpec.start.Unix() != timescaleSpec.start.Unix() || questSpec.start.Unix() != timescaleSpec.start.Unix() ||
			influxSpec.end.Unix() != timescaleSpec.end.Unix() || questSpec.end.Unix() != timescaleSpec.end.Unix() ||
			influxSpec.end.Sub(influxSpec.start) != timescaleSpec.end.Sub(timescaleSpec.start) ||
			questSpec.end.Sub(questSpec.start) != timescaleSpec.end.Sub(timescaleSpec.start) {
			fatal(fmt.Errorf("target query %d does not share generated hosts, metric, or one-second interval with TimescaleDB", i))
		}
		influxSQL, err := rewriteBounds(influxRaw, timescaleSpec.start, timescaleSpec.end, "influx")
		if err != nil {
			fatal(fmt.Errorf("rewrite influx query %d: %w", i, err))
		}
		questSQL, err := rewriteBounds(questRaw, timescaleSpec.start, timescaleSpec.end, "questdb")
		if err != nil {
			fatal(fmt.Errorf("rewrite QuestDB query %d: %w", i, err))
		}
		timescaleSQL, err := rewriteBounds(timescaleRaw, timescaleSpec.start, timescaleSpec.end, "timescaledb")
		if err != nil {
			fatal(fmt.Errorf("rewrite TimescaleDB query %d: %w", i, err))
		}
		influx[i].RawQuery = []byte(influxSQL)
		influx[i].StartTimestamp, influx[i].EndTimestamp = timescaleSpec.start.UnixNano(), timescaleSpec.end.UnixNano()
		influx[i].HumanDescription = setDescription(influx[i].HumanDescription, timescaleSpec.start)
		if err := setHTTPPath(&influx[i], "influx", influxSQL); err != nil {
			fatal(err)
		}
		quest[i].RawQuery = []byte(questSQL)
		quest[i].StartTimestamp, quest[i].EndTimestamp = timescaleSpec.start.UnixNano(), timescaleSpec.end.UnixNano()
		quest[i].HumanDescription = setDescription(quest[i].HumanDescription, timescaleSpec.start)
		if err := setHTTPPath(&quest[i], "questdb", questSQL); err != nil {
			fatal(err)
		}
		timescale[i].SqlQuery = []byte(timescaleSQL)
		timescale[i].HumanDescription = setDescription(timescale[i].HumanDescription, timescaleSpec.start)
		row := ManifestRow{
			Index:            i,
			HumanLabel:       string(timescale[i].HumanLabel),
			HumanDescription: string(timescale[i].HumanDescription),
			Hosts:            timescaleSpec.hosts,
			Metric:           timescaleSpec.metric,
			StartNS:          timescaleSpec.start.UnixNano(),
			EndNS:            timescaleSpec.end.UnixNano(),
			WindowNS:         int64(time.Minute),
			InfluxQuery:      influxSQL,
			QuestDBQuery:     questSQL,
			TimescaleQuery:   timescaleSQL,
		}
		if err := json.NewEncoder(manifest).Encode(row); err != nil {
			fatal(err)
		}
	}
	if err := manifest.Flush(); err != nil {
		fatal(err)
	}
	if err := manifestFile.Close(); err != nil {
		fatal(err)
	}
	if err := writeHTTP(*outDir+"/influx.gob", "InfluxDB", influx); err != nil {
		fatal(err)
	}
	if err := writeHTTP(*outDir+"/questdb.gob", "QuestDB", quest); err != nil {
		fatal(err)
	}
	if err := writeTimescale(*outDir+"/timescaledb.gob", timescale); err != nil {
		fatal(err)
	}
}

func fatal(err error) {
	fmt.Fprintln(os.Stderr, err)
	os.Exit(1)
}
