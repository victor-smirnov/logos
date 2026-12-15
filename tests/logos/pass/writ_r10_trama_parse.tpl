Hello, {{ name }}!
%%%
{% if a > 1 %}big{% elif a == 1 %}one{% else %}small{% endif %}
%%%
{% for x in items %}[{{ x.k }}]{% endfor %}
%%%
{% set y = a + 2 * b %}{{ y }}
%%%
  {%- if f -%}  trimmed  {%- endif -%}  
%%%
esc \{{ not a tag \}} and \\ and \`
%%%
{{- upper(s) -}} x {{ "lit" }}
%%%
broken {% if %}

%%%

%%%
just text { with } lone braces { % and {x
%%%
{{x}}{{y}}
%%%
a  {{- x }}  b  {{ y -}}  c
%%%
a  {%- set v = 1 %}  b  {% set w = 2 -%}  c
%%%
{% if a %}{% for i in xs %}{% if i > 2 %}<{{ i }}>{% else %}.{% endif %}{% endfor %}{% endif %}
%%%
{% if a == 1 %}1{% elif a == 2 %}2{% elif a == 3 %}3{% else %}?{% endif %}
%%%
{% for c in a.b.c %}{{ c.name }}:{{ c.v * 2 + 1 }};{% endfor %}
%%%
line one
  line two   
	{%- if t %}tab{% endif %}
%%%
{{ a > 0 ? "pos" : "neg" }} {{ a >= 1 && b != 2 || !c }} {{ "q\"uote" + s }}
%%%
{{ f(1, -2, 3.5, "s") }} {{ -x }} {{ (a + b) * c }} {{ a % 3 }}
%%%
{{ a - b }}|{{ a -}}|{{- b }}
%%%
unclosed {{ x
%%%
{% endif %}
%%%
{% for %}{% endfor %}
