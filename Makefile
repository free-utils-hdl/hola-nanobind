.PHONY: build rebuild test clean lint format help typecheck check qa \
		dist check-dist publish publish-test

build:
	@uv venv
	@uv pip install -c constraints.txt -b constraints.txt --reinstall-package hola-nano -e ".[all]" pytest mypy ruff twine

rebuild: clean build

dist:
	@rm -rf dist/*
	@uv build --build-constraints constraints.txt

test:
	@uv run --no-sync pytest

lint:
	@uv run --no-sync ruff check --fix .

format:
	@uv run --no-sync ruff format .

typecheck:
	@uv run --no-sync mypy src/

check: lint format typecheck test

qa: check

check-dist:
	@uv run --no-sync twine check dist/*

publish: check-dist
	@uv run --no-sync twine upload dist/*

publish-test: check-dist
	@uv run --no-sync twine upload --repository testpypi dist/*

clean:
	@rm -rf .pytest_cache
	@rm -rf __pycache__ tests/__pycache__ src/__pycache__ src/hola_nano/__pycache__
	@rm -rf build .venv dist
	@rm -rf src/*.so src/*.egg-info src/hola_nano/*.so

help:
	@echo "hola-nano build targets:"
	@echo "  build        Build and install via uv (default)"
	@echo "  rebuild      Clean and rebuild"
	@echo "  dist         Build wheel and sdist to dist/"
	@echo "  test         Run pytest"
	@echo "  lint         Run ruff linter"
	@echo "  format       Format code with ruff"
	@echo "  typecheck    Run mypy type checks"
	@echo "  check        Run lint, format, typecheck, and test"
	@echo "  check-dist   Check dist/* with twine"
	@echo "  publish      Upload to PyPI"
	@echo "  publish-test Upload to TestPyPI"
	@echo "  clean        Remove build artifacts"
