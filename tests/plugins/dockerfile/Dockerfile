# Build stage: compile the service.
FROM golang:1.22 AS build
ARG VERSION=dev
ENV CGO_ENABLED=0
WORKDIR /src
COPY go.mod go.sum ./
RUN go mod download
COPY . .
RUN go build -ldflags "-X main.version=${VERSION}" -o /out/server ./cmd/server

# Runtime stage.
FROM gcr.io/distroless/static AS runtime
ENV PORT=8080 LOG_LEVEL=info
LABEL org.opencontainers.image.source="https://example.com/repo"
COPY --from=build /out/server /server
EXPOSE 8080
USER nonroot
ENTRYPOINT ["/server"]
CMD ["--listen", ":8080"]
