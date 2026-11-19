// export_queries reads the TSBS gob query stream and writes a normalized JSONL
// manifest for the C++ adapter. It preserves the native query and extracts the
// host, metric, and half-open time range used by the selected single-groupby
// workloads.
package main

import (
	"bufio"
	"encoding/gob"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"regexp"
	"strconv"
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
	Format           string   `json:"format"`
	Index            int      `json:"index"`
	HumanLabel       string   `json:"human_label"`
	HumanDescription string   `json:"human_description"`
	NativeQuery      string   `json:"native_query"`
	Hosts            []uint64 `json:"hosts"`
	Metric           string   `json:"metric"`
	StartNS          int64    `json:"start_ns"`
	EndNS            int64    `json:"end_ns"`
	WindowNS         int64    `json:"window_ns"`
}

var (
	hostPattern   = regexp.MustCompile(`host_([0-9]+)`)
	metricPattern = regexp.MustCompile(`(?i)max\s*\(\s*(usage_[a-z_]+)\s*\)`)
	startPattern  = regexp.MustCompile(`(?i)(?:time|timestamp)\s*>=\s*'([^']+)'`)
	endPattern    = regexp.MustCompile(`(?i)(?:time|timestamp)\s*<\s*'([^']+)'`)
)

func parseTime(raw string) (time.Time, error) {
	formats := []string{
		time.RFC3339Nano,
		"2006-01-02 15:04:05.999999 -0700",
		"2006-01-02 15:04:05.999999999 -0700",
		"2006-01-02 15:04:05 -0700",
		"2006-01-02 15:04:05.999999-07:00",
	}
	for _, format := range formats {
		if parsed, err := time.Parse(format, raw); err == nil {
			return parsed.UTC(), nil
		}
	}
	return time.Time{}, fmt.Errorf("unsupported TSBS time literal %q", raw)
}

func extract(format string, index int, label, description, query string) (ManifestRow, error) {
	row := ManifestRow{
		Format:           format,
		Index:            index,
		HumanLabel:       label,
		HumanDescription: description,
		NativeQuery:      query,
		WindowNS:         int64(time.Minute),
	}
	seenHosts := make(map[uint64]bool)
	for _, match := range hostPattern.FindAllStringSubmatch(query, -1) {
		host, err := strconv.ParseUint(match[1], 10, 64)
		if err != nil {
			return row, err
		}
		if !seenHosts[host] {
			row.Hosts = append(row.Hosts, host)
			seenHosts[host] = true
		}
	}
	if len(row.Hosts) == 0 {
		return row, errors.New("query contains no host_N filter")
	}
	metric := metricPattern.FindStringSubmatch(query)
	if len(metric) != 2 {
		return row, errors.New("query is not a single max(usage_*) aggregation")
	}
	row.Metric = metric[1]
	start := startPattern.FindStringSubmatch(query)
	end := endPattern.FindStringSubmatch(query)
	if len(start) != 2 || len(end) != 2 {
		return row, errors.New("query is missing a half-open time range")
	}
	startTime, err := parseTime(start[1])
	if err != nil {
		return row, err
	}
	endTime, err := parseTime(end[1])
	if err != nil {
		return row, err
	}
	row.StartNS = startTime.UnixNano()
	row.EndNS = endTime.UnixNano()
	if row.StartNS >= row.EndNS {
		return row, errors.New("query has an invalid half-open range")
	}
	return row, nil
}

func main() {
	format := flag.String("format", "", "TSBS target format: influx, questdb, or timescaledb")
	inputPath := flag.String("input", "", "TSBS gob query stream")
	outputPath := flag.String("output", "-", "JSONL output path, or - for stdout")
	flag.Parse()
	if *format == "" || *inputPath == "" {
		fmt.Fprintln(os.Stderr, "usage: go run export_queries.go --format FORMAT --input queries.gob [--output manifest.jsonl]")
		os.Exit(2)
	}
	input, err := os.Open(*inputPath)
	if err != nil {
		fatal(err)
	}
	defer input.Close()
	var output io.Writer = os.Stdout
	if *outputPath != "-" {
		file, err := os.Create(*outputPath)
		if err != nil {
			fatal(err)
		}
		defer file.Close()
		output = file
	}
	writer := bufio.NewWriter(output)
	decoder := gob.NewDecoder(input)
	count := 0
	for {
		var label, description, nativeQuery []byte
		switch *format {
		case "influx", "questdb":
			var query HTTPQuery
			if err := decoder.Decode(&query); err != nil {
				if err == io.EOF {
					if err := writer.Flush(); err != nil {
						fatal(err)
					}
					return
				}
				fatal(err)
			}
			label, description, nativeQuery = query.HumanLabel, query.HumanDescription, query.RawQuery
		case "timescaledb":
			var query TimescaleQuery
			if err := decoder.Decode(&query); err != nil {
				if err == io.EOF {
					if err := writer.Flush(); err != nil {
						fatal(err)
					}
					return
				}
				fatal(err)
			}
			label, description, nativeQuery = query.HumanLabel, query.HumanDescription, query.SqlQuery
		default:
			fatal(fmt.Errorf("unsupported format %q", *format))
		}
		row, err := extract(*format, count, string(label), string(description), string(nativeQuery))
		if err != nil {
			fatal(fmt.Errorf("query %d: %w", count, err))
		}
		if err := json.NewEncoder(writer).Encode(row); err != nil {
			fatal(err)
		}
		count++
	}
}

func fatal(err error) {
	fmt.Fprintln(os.Stderr, err)
	os.Exit(1)
}
